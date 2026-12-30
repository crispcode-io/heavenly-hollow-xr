#include "core/sound_mixer.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr float kRate = float(Audio::kRate);
constexpr float kHeadRadius = 0.0875f, kSpeedOfSound = 343.f;
constexpr float kStealFade = 0.008f;   // seconds

inline float smoothCoef(float seconds, int frames) { return 1.f - std::exp(-float(frames) / (seconds * kRate)); }
}  // namespace

SampleMixer::SampleMixer(SoundBank& bank) : bank_(bank) {
    for (int& l : last_) l = -1;
    std::memset(mono_, 0, sizeof(mono_));
    std::memset(stereo_, 0, sizeof(stereo_));
    std::memset(stemBuf_, 0, sizeof(stemBuf_));
}

// Where a placed sound is heard from, as gains, ear delays and a low-pass. Head space: +x right, +y up, -z ahead.
SampleMixer::Target SampleMixer::targetFor(const SoundCue& cue, vec3 at, const Pose& head) const {
    vec3 rel = head.inverseTransform(at);
    float d = length(rel);
    float lat = d > 1e-4f ? rel.x / d : 0.f;          // -1 hard left .. 1 hard right
    float ahead = d > 1e-4f ? -rel.z / d : 1.f;       // 1 straight ahead .. -1 behind
    lat *= smoothstep(0.02f, 0.10f, d);               // a sound at (or in) the head is in the middle
    float dist = 1.f / (1.f + cue.rolloff * std::max(0.f, d - cue.nearDist) / cue.nearDist);
    float al = std::fabs(lat);
    float gNear = (1.f + 0.30f * al) * dist, gFar = (1.f - 0.60f * al) * dist;   // up to ~10 dB between the ears
    // Woodworth's spherical head: the far ear hears it up to 0.66 ms later.
    float itd = kHeadRadius / kSpeedOfSound * (std::asin(std::min(al, 1.f)) + al) * kRate;
    // Duller with distance (about 10 kHz at a metre, 6 kHz at two), and behind you (the head and ears shade it:
    // straight behind, 0.4 x the cutoff ahead), which is most of what tells front from back without an HRTF.
    float fc = 30000.f * std::pow(cue.nearDist / std::max(d, cue.nearDist), 0.8f) * (0.7f + 0.3f * ahead);
    fc = std::clamp(fc, 1000.f, 30000.f);
    float a = 1.f - std::exp(-6.2831853f * fc / kRate);
    Target t;
    t.gL = lat > 0 ? gFar : gNear;
    t.gR = lat > 0 ? gNear : gFar;
    t.dL = lat > 0 ? itd : 0.f;
    t.dR = lat > 0 ? 0.f : itd;
    t.a = a;
    return t;
}

int SampleMixer::pickVariant(int e, int n) {
    int k = 0;
    if (n > 1) {
        int prev = last_[e];
        k = std::min(int((rnd() * 0.5f + 0.5f) * (prev >= 0 ? n - 1 : n)), (prev >= 0 ? n - 2 : n - 1));
        if (prev >= 0 && k >= prev) ++k;   // never the same one twice running
        if (k == prev) ++stats.repeats;
    }
    last_[e] = k;
    if (k < 8) ++stats.picks[e][k];
    return k;
}

void SampleMixer::trigger(SoundEv ev, int count, int offset, const SoundCues& c) {
    const int e = int(ev);
    if (ev == SoundEv::Bloom) bloomEnv_ = 1;
    if (ev == SoundEv::Chime) visitorEnv_ = 1;
    if (e >= kFirstLoopEv) return;
    const SoundCue& cue = bank_.cue[e];
    if (!cue.present || cue.clips.empty()) return;
    bool placed = cue.spatial && (ev == SoundEv::NightBell || c.placedAt[e] == c.count(ev));
    vec3 at = c.at[e];
    if (ev == SoundEv::NightBell) {   // far off, somewhere round you and a little above
        float a = rnd() * 3.14159265f;
        at = c.head.p + vec3(std::sin(a) * 4.f, 1.5f, -std::cos(a) * 4.f);
    }
    count = std::min(count, 3);   // a burst of the same event in one block: three is plenty
    for (int k = 0; k < count; ++k) startVoice(e, cue, placed, at, offset, c.head);
}

void SampleMixer::startVoice(int e, const SoundCue& cue, bool placed, vec3 at, int offset, const Pose& head) {
    // The cap: one too many steals the quietest (by volume and how far through it is), which fades out.
    int playing = 0;
    Voice* quiet = nullptr;
    float quietLoud = 1e9f;
    for (Voice& v : voices_) {
        if (v.state != Voice::Playing) continue;
        ++playing;
        float loud = v.gain * (v.spatial ? std::max(v.sp.gL, v.sp.gR) : 1.f) *
                     (1.f - float(v.pos) / float(std::max(1, v.clip->frames)));
        if (loud < quietLoud) { quietLoud = loud; quiet = &v; }
    }
    if (playing >= bank_.voiceCap && quiet) { quiet->state = Voice::Stopping; ++stats.steals; }
    Voice* slot = nullptr;
    for (Voice& v : voices_) if (v.state == Voice::Free) { slot = &v; break; }
    if (!slot) {   // every slot busy (fading steals): cut the faintest fade short
        for (Voice& v : voices_)
            if (v.state == Voice::Stopping && (!slot || v.fade < slot->fade)) slot = &v;
        if (!slot) return;
        ++stats.cuts;
    }
    int var = pickVariant(e, int(cue.clips.size()));
    Voice& v = *slot;
    v = Voice{};
    v.state = Voice::Playing;
    v.clip = &bank_.clips[size_t(cue.clips[size_t(var)])];
    v.cue = &cue;
    v.rate = cue.pitch > 0 ? std::exp2(cue.pitch * rnd() / 12.f) : 1.f;
    v.gain = cue.volume;
    v.duck = cue.duck;
    v.delay = std::max(0, offset);
    v.ev = e;
    v.spatial = placed;
    v.at = placed ? at : vec3(0, 0, 0);
    if (placed) {
        Target t = targetFor(cue, v.at, head);
        v.sp.gL = t.gL; v.sp.gR = t.gR; v.sp.dL = t.dL; v.sp.dR = t.dR; v.sp.a = t.a;
        v.sp.ready = true;
    }
    ++stats.started;
}

// Plays a clip into mono_ (folded to mono) or stereo_. Returns the frames written; fewer than n when it ends.
int SampleMixer::pull(const SoundClip& clip, double& pos, float rate, bool loop, int n, bool stereo) {
    const float* p = clip.pcm.data();
    const int ch = clip.channels, len = clip.frames;
    int i = 0;
    if (rate == 1.f && pos == std::floor(pos)) {   // straight copy: the file's samples exactly
        int at = int(pos);
        while (i < n) {
            if (at >= len) { if (!loop) break; at = 0; }
            int run = std::min(n - i, len - at);
            for (int k = 0; k < run; ++k, ++i, ++at) {
                float l = p[size_t(at) * ch], r = ch > 1 ? p[size_t(at) * ch + 1] : l;
                if (stereo) { stereo_[i * 2] = l; stereo_[i * 2 + 1] = r; }
                else mono_[i] = ch > 1 ? 0.5f * (l + r) : l;
            }
        }
        pos = at;
        return i;
    }
    for (; i < n; ++i) {
        if (pos >= len) { if (!loop) break; pos -= len; }
        int a = int(pos), b = a + 1;
        float t = float(pos - a);
        if (b >= len) b = loop ? 0 : len - 1;
        float l = p[size_t(a) * ch] + (p[size_t(b) * ch] - p[size_t(a) * ch]) * t;
        float r = ch > 1 ? p[size_t(a) * ch + 1] + (p[size_t(b) * ch + 1] - p[size_t(a) * ch + 1]) * t : l;
        if (stereo) { stereo_[i * 2] = l; stereo_[i * 2 + 1] = r; }
        else mono_[i] = ch > 1 ? 0.5f * (l + r) : l;
        pos += rate;
    }
    return i;
}

void SampleMixer::mixFlat(const float* src, bool stereo, int n, float* out, float g0, float g1) {
    float g = g0, dg = (g1 - g0) / float(std::max(1, n));
    for (int i = 0; i < n; ++i, g += dg) {
        float l = stereo ? src[i * 2] : src[i], r = stereo ? src[i * 2 + 1] : src[i];
        out[i * 2] += l * g;
        out[i * 2 + 1] += r * g;
    }
}

void SampleMixer::mixPlaced(Space& sp, const Target& t, const float* mono, int n, float* out, float g0, float g1) {
    if (!sp.ready) { sp.gL = t.gL; sp.gR = t.gR; sp.dL = t.dL; sp.dR = t.dR; sp.a = t.a; sp.ready = true; }
    const float inv = 1.f / float(std::max(1, n));
    float gL = sp.gL, gR = sp.gR, dL = sp.dL, dR = sp.dR, a = sp.a, z = sp.z, g = g0;
    const float sgL = (t.gL - gL) * inv, sgR = (t.gR - gR) * inv, sdL = (t.dL - dL) * inv, sdR = (t.dR - dR) * inv;
    const float sa = (t.a - a) * inv, sg = (g1 - g0) * inv;
    uint32_t w = sp.w;
    constexpr uint32_t m = kLine - 1;
    for (int i = 0; i < n; ++i) {
        z += a * (mono[i] - z);
        sp.line[w & m] = z;
        float pl = float(w) - dL, pr = float(w) - dR;
        // Fractional delay: linear between the two nearest samples.
        int il = int(std::floor(pl)), ir = int(std::floor(pr));
        float fl = pl - float(il), fr = pr - float(ir);
        float l = sp.line[uint32_t(il) & m] + (sp.line[uint32_t(il + 1) & m] - sp.line[uint32_t(il) & m]) * fl;
        float r = sp.line[uint32_t(ir) & m] + (sp.line[uint32_t(ir + 1) & m] - sp.line[uint32_t(ir) & m]) * fr;
        out[i * 2] += l * gL * g;
        out[i * 2 + 1] += r * gR * g;
        ++w;
        gL += sgL; gR += sgR; dL += sdL; dR += sdR; a += sa; g += sg;
    }
    sp.gL = t.gL; sp.gR = t.gR; sp.dL = t.dL; sp.dR = t.dR; sp.a = t.a; sp.z = z; sp.w = w;
}

void SampleMixer::render(float* out, int frames, const SoundCues& c, float fx0, float fx1, float mu0, float mu1) {
    for (int done = 0; done < frames;) {
        int n = std::min(kBlock, frames - done);
        float t0 = float(done) / frames, t1 = float(done + n) / frames;
        renderBlock(out + done * 2, n, c, fx0 + (fx1 - fx0) * t0, fx0 + (fx1 - fx0) * t1, mu0 + (mu1 - mu0) * t0,
                    mu0 + (mu1 - mu0) * t1);
        done += n;
    }
}

void SampleMixer::renderBlock(float* out, int n, const SoundCues& c, float fx0, float fx1, float mu0, float mu1) {
    const float dt = float(n) / kRate;
    float duckWant = extDuck_;

    // ---- One-shots ----
    int playing = 0, sounding = 0;
    for (Voice& v : voices_) {
        if (v.state == Voice::Free) continue;
        int skip = std::min(v.delay, n);
        v.delay -= skip;
        int m = n - skip;
        if (m <= 0) { ++sounding; if (v.state == Voice::Playing) { ++playing; duckWant = std::max(duckWant, v.duck); } continue; }
        int got = pull(*v.clip, v.pos, v.rate, v.cue->loop, m, !v.spatial);
        float* buf = v.spatial ? mono_ : stereo_;
        if (v.state == Voice::Stopping) {   // fade out the stolen voice
            const float step = 1.f / (kStealFade * kRate);
            for (int i = 0; i < got; ++i) {
                v.fade = std::max(0.f, v.fade - step);
                if (v.spatial) buf[i] *= v.fade;
                else { buf[i * 2] *= v.fade; buf[i * 2 + 1] *= v.fade; }
            }
        }
        float g0 = v.gain * fx0, g1 = v.gain * fx1;
        if (v.spatial) mixPlaced(v.sp, targetFor(*v.cue, v.at, c.head), buf, got, out + skip * 2, g0, g1);
        else mixFlat(buf, true, got, out + skip * 2, g0, g1);
        if (got < m || (v.state == Voice::Stopping && v.fade <= 0)) { v.state = Voice::Free; continue; }
        ++sounding;
        if (v.state == Voice::Playing) { ++playing; duckWant = std::max(duckWant, v.duck); }
    }
    stats.playing = playing;
    stats.sounding = sounding;
    stats.maxPlaying = std::max(stats.maxPlaying, playing);
    stats.maxSounding = std::max(stats.maxSounding, sounding);

    // ---- Beds: loops whose loudness follows the game's levels ----
    const bool wetToo = bank_.cue[int(SoundEv::Scrape)].present && bank_.cue[int(SoundEv::ScrapeWet)].present;
    for (int e = kFirstLoopEv; e < kSoundEvents; ++e) {
        const SoundCue& cue = bank_.cue[e];
        if (!cue.present) continue;
        Bed& b = beds_[e - kFirstLoopEv];
        float want = 0, up = 0.012f, down = 0.090f;
        switch (SoundEv(e)) {
            case SoundEv::Scrape: want = c.scrape * (wetToo ? 1.f - c.grit : 1.f); break;
            case SoundEv::ScrapeWet: want = c.scrape * (wetToo ? c.grit : 1.f); break;
            case SoundEv::Pour: want = c.pour; break;
            case SoundEv::Spray: want = c.spray; break;
            case SoundEv::Water: want = c.water; down = 0.18f; break;
            case SoundEv::Rain: want = c.rain; up = down = 0.8f; break;
            case SoundEv::Night: want = c.night; up = down = 0.8f; break;
            case SoundEv::Purr: want = c.purr; up = 0.25f; down = 0.6f; break;
            default: break;
        }
        const int posEv = e == int(SoundEv::ScrapeWet) ? int(SoundEv::Scrape) : e;
        const bool placed = cue.spatial && c.placedAt[posEv] != 0;
        if (!cue.loop) {   // "loop = no": the file plays once each time the level rises from silence
            if (want > 0.15f && !b.on && !cue.clips.empty()) startVoice(e, cue, placed, c.at[posEv], 0, c.head);
            b.on = want > 0.15f || (b.on && want > 0.05f);
            continue;
        }
        float lv0 = b.lv;
        b.lv += (want - b.lv) * smoothCoef(want > b.lv ? up : down, n);
        // Silent: rest (a stream pauses where it is; a decoded loop picks a new variant and start next time).
        const bool resting = b.lv < 1e-4f && want <= 0;
        if (resting && lv0 < 1e-4f) { b.lv = 0; b.on = false; continue; }
        if (resting) b.lv = 0;
        int got = 0;
        if (cue.stream >= 0) {
            SoundStream& s = *bank_.streams[size_t(cue.stream)];
            got = s.read(stereo_, n);
            if (got < n) { ++stats.underruns; std::memset(stereo_ + got * 2, 0, sizeof(float) * 2 * (n - got)); }
            got = n;
            if (placed) for (int i = 0; i < n; ++i) mono_[i] = 0.5f * (stereo_[i * 2] + stereo_[i * 2 + 1]);
        } else {
            if (!b.on) {
                b.clip = cue.clips[size_t(pickVariant(e, int(cue.clips.size())))];
                const SoundClip& cl = bank_.clips[size_t(b.clip)];
                b.pos = std::floor((rnd() * 0.5f + 0.5f) * float(cl.frames - 1));   // start somewhere in the loop
                b.on = true;
            }
            got = pull(bank_.clips[size_t(b.clip)], b.pos, 1.f, true, n, !placed);
        }
        float g0 = lv0 * cue.volume * fx0, g1 = b.lv * cue.volume * fx1;
        if (placed) mixPlaced(b.sp, targetFor(cue, c.at[posEv], c.head), mono_, got, out, g0, g1);
        else mixFlat(stereo_, true, got, out, g0, g1);
        if (resting) b.on = false;
    }

    // ---- Music ----
    workEnv_ += ((std::max(c.scrape, c.pour) > 0.05f ? 1.f : 0.f) - workEnv_) *
                smoothCoef(std::max(c.scrape, c.pour) > 0.05f ? 1.5f : 6.f, n);
    bloomEnv_ *= std::exp(-dt / 4.f);
    visitorEnv_ *= std::exp(-dt / 2.7f);
    const float dipA = 1.f - duckEnv_;
    duckEnv_ += (duckWant - duckEnv_) * smoothCoef(duckWant > duckEnv_ ? 0.04f : 0.7f, n);
    const float dipB = 1.f - duckEnv_;
    stats.duck = duckEnv_;
    float in[kMusicIns];
    const float h = c.hour;
    in[int(MusicIn::Always)] = 1;
    in[int(MusicIn::Playing)] = c.playing ? 1.f : 0.f;
    in[int(MusicIn::Day)] = 1.f - c.dark;
    in[int(MusicIn::Night)] = c.dark;
    in[int(MusicIn::Dawn)] = smoothstep(4.8f, 6.0f, h) * (1.f - smoothstep(6.5f, 8.0f, h));
    in[int(MusicIn::Dusk)] = smoothstep(18.0f, 19.3f, h) * (1.f - smoothstep(19.8f, 21.0f, h));
    in[int(MusicIn::Rain)] = c.rain;
    in[int(MusicIn::Clear)] = saturate((0.45f - c.overcast) / 0.3f);
    in[int(MusicIn::Overcast)] = c.overcast;
    in[int(MusicIn::Work)] = workEnv_;
    in[int(MusicIn::Bloom)] = bloomEnv_;
    in[int(MusicIn::Visitor)] = visitorEnv_;
    std::memcpy(stats.musicIn, in, sizeof(in));
    // The playlist: one track at a time, a pause, then another (never the same twice running).
    if (!bank_.tracks.empty()) {
        const int nt = int(bank_.tracks.size());
        if (track_ < 0) {
            trackGapLeft_ -= dt;
            if (trackGapLeft_ <= 0) {
                int k = std::min(int((rnd() * 0.5f + 0.5f) * float(nt)), nt - 1);
                if (nt > 1 && k == lastTrack_) k = (k + 1 + std::min(int((rnd() * 0.5f + 0.5f) * float(nt - 1)), nt - 2)) % nt;
                if (lastTrack_ < 0 && bank_.titleTrack >= 0) k = bank_.titleTrack;   // first, under the main menu: the title track
                track_ = k;
                trackPos_ = 0;
            }
        }
        if (track_ >= 0) {
            const SoundTrack& t = bank_.tracks[size_t(track_)];
            SoundStream& s = *bank_.streams[size_t(t.stream)];
            const int64_t left = s.frames48() - trackPos_;
            const int want = int(std::min<int64_t>(n, std::max<int64_t>(left, 0)));
            if (s.ready() >= uint32_t(want)) {
                const int got = s.read(trackBuf_, want);
                if (got < n) std::memset(trackBuf_ + got * 2, 0, sizeof(float) * 2 * size_t(n - got));
                trackPos_ += got;
                const float g = t.volume * bank_.musicVolume;
                mixFlat(trackBuf_, true, n, out, g * mu0 * dipA, g * mu1 * dipB);
            } else {
                ++stats.underruns;
            }
            if (trackPos_ >= s.frames48()) {
                lastTrack_ = track_;
                track_ = -1;
                trackGapLeft_ = bank_.trackGap;
            }
        }
        stats.track = track_;
    }
    const int ns = int(bank_.stems.size());
    if (ns == 0) return;
    // Stems loop in step: they are read only when every one has the block ready.
    bool ready = true;
    for (int k = 0; k < ns; ++k)
        if (bank_.streams[size_t(bank_.stems[size_t(k)].stream)]->ready() < uint32_t(n)) ready = false;
    if (!ready) { ++stats.underruns; return; }
    for (int k = 0; k < ns; ++k) {
        const SoundStem& st = bank_.stems[size_t(k)];
        bank_.streams[size_t(st.stream)]->read(stemBuf_[k], n);
        float want = st.base;
        for (int m = 0; m < kMusicIns; ++m) want += st.follow[m] * in[m];
        want = saturate(want);
        float lv0 = stemLv_[k];
        stemLv_[k] += (want - stemLv_[k]) * smoothCoef(std::max(0.05f, st.fade) / 3.f, n);   // ~95% of the way in `fade`
        stats.stem[k] = stemLv_[k];
        float s = st.volume * bank_.musicVolume;
        mixFlat(stemBuf_[k], true, n, out, lv0 * s * mu0 * dipA, stemLv_[k] * s * mu1 * dipB);
    }
}
