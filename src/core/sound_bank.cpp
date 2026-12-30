#include "core/sound_bank.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include "core/log.h"
#define STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "stb/stb_vorbis.c"

namespace {
constexpr int kRate = Audio::kRate;
constexpr float kStreamOver = 10.f;   // loops longer than this (seconds) stream unless the cue says otherwise

// Catmull-Rom between b and c at t (0..1).
inline float hermite(float a, float b, float c, float d, float t) {
    float c1 = 0.5f * (c - a), c2 = a - 2.5f * b + 2.f * c - 0.5f * d, c3 = 0.5f * (d - a) + 1.5f * (b - c);
    return ((c3 * t + c2) * t + c1) * t + b;
}

bool decodeAll(const std::vector<uint8_t>& ogg, SoundClip& out) {
    int err = 0;
    stb_vorbis* v = stb_vorbis_open_memory(ogg.data(), int(ogg.size()), &err, nullptr);
    if (!v) { LOGW("sound: %s is not an OGG Vorbis file (error %d)", out.path.c_str(), err); return false; }
    stb_vorbis_info info = stb_vorbis_get_info(v);
    int ch = info.channels, oc = std::min(ch, 2);
    std::vector<float> buf(size_t(4096) * ch), pcm;
    for (;;) {
        int n = stb_vorbis_get_samples_float_interleaved(v, ch, buf.data(), int(buf.size()));
        if (n <= 0) break;
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < oc; ++c) pcm.push_back(buf[size_t(i) * ch + c]);
    }
    stb_vorbis_close(v);
    int frames = int(pcm.size() / oc);
    if (frames == 0) { LOGW("sound: %s decoded to nothing", out.path.c_str()); return false; }
    if (int(info.sample_rate) != kRate) {
        // Converted once here; 48 kHz files are used as they are.
        double ratio = double(info.sample_rate) / kRate;
        int outFrames = int(std::floor((frames - 1) / ratio)) + 1;
        std::vector<float> r(size_t(outFrames) * oc);
        auto at = [&](int i, int c) { return pcm[size_t(std::clamp(i, 0, frames - 1)) * oc + c]; };
        for (int k = 0; k < outFrames; ++k) {
            double x = k * ratio;
            int i = int(x);
            float t = float(x - i);
            for (int c = 0; c < oc; ++c) r[size_t(k) * oc + c] = hermite(at(i - 1, c), at(i, c), at(i + 1, c), at(i + 2, c), t);
        }
        LOGI("sound: %s is %u Hz; converted to 48 kHz at load", out.path.c_str(), info.sample_rate);
        pcm.swap(r);
        frames = outFrames;
    }
    out.pcm.swap(pcm);
    out.channels = oc;
    out.frames = frames;
    return true;
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> w;
    std::istringstream in(s);
    for (std::string t; in >> t;) w.push_back(t);
    return w;
}
bool yes(const std::string& v) { return v == "yes" || v == "1" || v == "true" || v == "on"; }
int eventByName(const std::string& n) {
    for (int e = 0; e < kSoundEvents; ++e)
        if (n == soundEventName(SoundEv(e))) return e;
    return -1;
}
int musicInByName(const std::string& n) {
    for (int m = 0; m < kMusicIns; ++m)
        if (n == musicInName(MusicIn(m))) return m;
    return -1;
}
// The procedural sound an event stands for (scrape_wet is the same hiss as scrape).
int proceduralOf(int e) { return e == int(SoundEv::ScrapeWet) ? int(SoundEv::Scrape) : e; }
}  // namespace

bool decodeOggClip(const std::vector<uint8_t>& ogg, SoundClip& out) { return decodeAll(ogg, out); }

const char* soundEventName(SoundEv e) {
    static const char* n[kSoundEvents] = {"grab", "drop", "thud", "click", "plop", "chime", "bloom", "night_bell", "meow",
                                          "scrape", "scrape_wet", "pour", "spray", "water", "rain", "night", "purr"};
    return int(e) < kSoundEvents ? n[int(e)] : "?";
}
const char* musicInName(MusicIn m) {
    static const char* n[kMusicIns] = {"always", "playing", "day", "night", "dawn", "dusk", "rain", "clear",
                                       "overcast", "work", "bloom", "visitor"};
    return int(m) < kMusicIns ? n[int(m)] : "?";
}

// ---------------- SoundStream ----------------
SoundStream::~SoundStream() {
    if (dec_) stb_vorbis_close(static_cast<stb_vorbis*>(dec_));
}

bool SoundStream::open(std::vector<uint8_t>&& ogg, bool loop, const std::string& path) {
    ogg_ = std::move(ogg);
    path_ = path;
    loop_ = loop;
    int err = 0;
    stb_vorbis* v = stb_vorbis_open_memory(ogg_.data(), int(ogg_.size()), &err, nullptr);
    if (!v) { LOGW("sound: %s is not an OGG Vorbis file (error %d)", path.c_str(), err); return false; }
    dec_ = v;
    stb_vorbis_info info = stb_vorbis_get_info(v);
    channels_ = info.channels;
    rate_ = int(info.sample_rate);
    frames48_ = int64_t(double(stb_vorbis_stream_length_in_samples(v)) * kRate / rate_ + 0.5);
    raw_.resize(size_t(1024) * channels_);
    in_.resize(size_t(1024) * 2);
    if (rate_ != kRate) LOGI("sound: %s is %d Hz; resampled as it streams (48 kHz files are used as they are)", path.c_str(), rate_);
    pump();
    return true;
}

bool SoundStream::decodeMore() {
    stb_vorbis* v = static_cast<stb_vorbis*>(dec_);
    int n = stb_vorbis_get_samples_float_interleaved(v, channels_, raw_.data(), int(raw_.size()));
    if (n <= 0) {
        if (!loop_) return false;
        stb_vorbis_seek_start(v);   // round again: the next sample is the file's first
        n = stb_vorbis_get_samples_float_interleaved(v, channels_, raw_.data(), int(raw_.size()));
        if (n <= 0) return false;
    }
    for (int i = 0; i < n; ++i) {
        float l = raw_[size_t(i) * channels_], r = channels_ > 1 ? raw_[size_t(i) * channels_ + 1] : l;
        in_[size_t(i) * 2] = l;
        in_[size_t(i) * 2 + 1] = r;
    }
    inPos_ = 0;
    inLen_ = n;
    decoded_ += uint64_t(n);
    return true;
}

void SoundStream::pump() {
    if (!dec_ || ended_.load(std::memory_order_relaxed)) return;
    uint32_t w = w_.load(std::memory_order_relaxed), r = r_.load(std::memory_order_acquire);
    uint32_t space = kRingFrames - (w - r);
    const uint32_t mask = kRingFrames - 1;
    auto next = [&](float* f) {   // the next frame at the file's rate
        if (inPos_ >= inLen_ && !decodeMore()) return false;
        f[0] = in_[size_t(inPos_) * 2];
        f[1] = in_[size_t(inPos_) * 2 + 1];
        ++inPos_;
        return true;
    };
    if (rate_ == kRate) {
        while (space > 0) {
            float f[2];
            if (!next(f)) { ended_.store(true, std::memory_order_release); break; }
            ring_[size_t(w & mask) * 2] = f[0];
            ring_[size_t(w & mask) * 2 + 1] = f[1];
            ++w; --space;
        }
    } else {
        const double ratio = double(rate_) / kRate;
        if (!primed_) {
            float f[2] = {0, 0};
            next(f);
            for (int c = 0; c < 2; ++c) hist_[0][c] = hist_[1][c] = f[c];
            for (int k = 2; k < 4; ++k) { next(f); hist_[k][0] = f[0]; hist_[k][1] = f[1]; }
            primed_ = true;
        }
        while (space > 0) {
            float t = float(phase_);
            for (int c = 0; c < 2; ++c)
                ring_[size_t(w & mask) * 2 + c] = hermite(hist_[0][c], hist_[1][c], hist_[2][c], hist_[3][c], t);
            ++w; --space;
            phase_ += ratio;
            bool done = false;
            while (phase_ >= 1.0) {
                phase_ -= 1.0;
                std::memmove(hist_[0], hist_[1], sizeof(float) * 6);
                if (!next(hist_[3])) { done = true; break; }
            }
            if (done) { ended_.store(true, std::memory_order_release); break; }
        }
    }
    w_.store(w, std::memory_order_release);
}

int SoundStream::read(float* stereo, int frames) {
    uint32_t r = r_.load(std::memory_order_relaxed), w = w_.load(std::memory_order_acquire);
    int n = int(std::min<uint32_t>(uint32_t(frames), w - r));
    const uint32_t mask = kRingFrames - 1;
    uint32_t i0 = r & mask, first = std::min<uint32_t>(uint32_t(n), kRingFrames - i0);
    std::memcpy(stereo, &ring_[size_t(i0) * 2], sizeof(float) * 2 * first);
    if (uint32_t(n) > first) std::memcpy(stereo + first * 2, &ring_[0], sizeof(float) * 2 * (n - first));
    r_.store(r + uint32_t(n), std::memory_order_release);
    return n;
}

// ---------------- SoundBank ----------------
bool SoundBank::empty() const {
    for (const SoundCue& c : cue)
        if (c.present) return false;
    return stems.empty() && tracks.empty();
}

bool SoundBank::load(AssetReader read, const char* cueFile) {
    std::vector<uint8_t> text;
    if (!read || !read(cueFile, text)) { LOGI("sound: no %s; procedural sounds only", cueFile); return false; }
    std::string dir(cueFile);
    dir = dir.substr(0, dir.find_last_of('/') + 1);

    // Pass 1: parse into blocks of key = value.
    struct Block { std::string head; std::vector<std::pair<std::string, std::string>> kv; int line; };
    std::vector<Block> blocks;
    {
        std::istringstream in(std::string(text.begin(), text.end()));
        std::string line;
        int ln = 0;
        while (std::getline(in, line)) {
            ++ln;
            size_t hash = line.find('#');
            if (hash != std::string::npos) line.resize(hash);
            line = trim(line);
            if (line.empty()) continue;
            if (line.front() == '[' && line.back() == ']') { blocks.push_back({trim(line.substr(1, line.size() - 2)), {}, ln}); continue; }
            size_t eq = line.find('=');
            if (eq == std::string::npos || blocks.empty()) { LOGW("sound: %s:%d: not understood: %s", cueFile, ln, line.c_str()); continue; }
            blocks.back().kv.push_back({trim(line.substr(0, eq)), trim(line.substr(eq + 1))});
        }
    }

    auto loadClip = [&](const std::string& rel) -> int {
        for (size_t k = 0; k < clips.size(); ++k)   // a file two cues share is decoded once
            if (clips[k].path == dir + rel) return int(k);
        SoundClip c;
        c.path = dir + rel;
        std::vector<uint8_t> ogg;
        if (!read(c.path.c_str(), ogg)) { LOGW("sound: %s is missing", c.path.c_str()); return -1; }
        if (!decodeAll(ogg, c)) return -1;
        clips.push_back(std::move(c));
        return int(clips.size()) - 1;
    };
    auto openStream = [&](const std::string& rel, bool loop) -> int {
        std::string path = dir + rel;
        std::vector<uint8_t> ogg;
        if (!read(path.c_str(), ogg)) { LOGW("sound: %s is missing", path.c_str()); return -1; }
        auto s = std::make_unique<SoundStream>();
        if (!s->open(std::move(ogg), loop, path)) return -1;
        streams.push_back(std::move(s));
        return int(streams.size()) - 1;
    };
    // How long a file is, without decoding it (to decide whether a loop streams).
    auto seconds = [&](const std::string& rel) -> float {
        std::vector<uint8_t> ogg;
        if (!read((dir + rel).c_str(), ogg)) return 0;
        int err = 0;
        stb_vorbis* v = stb_vorbis_open_memory(ogg.data(), int(ogg.size()), &err, nullptr);
        if (!v) return 0;
        float s = stb_vorbis_stream_length_in_seconds(v);
        stb_vorbis_close(v);
        return s;
    };

    float musicFade = 8;
    std::string titleName;
    for (const Block& b : blocks) {
        std::vector<std::string> hw = words(b.head);
        if (hw.empty()) continue;
        auto get = [&](const char* k, const std::string& def = "") {
            for (auto& p : b.kv) if (p.first == k) return p.second;
            return def;
        };
        if (hw[0] == "mixer") {
            voiceCap = std::clamp(std::atoi(get("voices", "16").c_str()), 1, 32);
        } else if (hw[0] == "music") {
            musicVolume = float(std::atof(get("volume", "1").c_str()));
            musicFade = float(std::atof(get("fade", "8").c_str()));
            trackGap = std::max(0.f, float(std::atof(get("gap", "5").c_str())));
            titleName = get("title");
        } else if (hw[0] == "track") {
            SoundTrack t;
            t.name = hw.size() > 1 ? hw[1] : "track";
            std::string file = get("file");
            if (file.empty()) continue;
            t.stream = openStream(file, true);
            if (t.stream < 0) continue;
            t.volume = float(std::atof(get("volume", "1").c_str()));
            tracks.push_back(t);
        } else if (hw[0] == "stem") {
            if (int(stems.size()) >= kMaxStems) { LOGW("sound: %s:%d: more than %d stems; the rest are ignored", cueFile, b.line, kMaxStems); continue; }
            SoundStem st;
            st.name = hw.size() > 1 ? hw[1] : "stem";
            std::string file = get("file");
            if (file.empty()) continue;   // a stem with no file yet: nothing to play
            st.stream = openStream(file, true);
            if (st.stream < 0) continue;
            st.volume = float(std::atof(get("volume", "1").c_str()));
            st.base = float(std::atof(get("base", "0").c_str()));
            st.fade = float(std::atof(get("fade", std::to_string(musicFade)).c_str()));
            std::vector<std::string> f = words(get("follow"));
            for (size_t i = 0; i + 1 < f.size(); i += 2) {
                int m = musicInByName(f[i]);
                if (m < 0) { LOGW("sound: %s:%d: stem %s follows unknown input '%s'", cueFile, b.line, st.name.c_str(), f[i].c_str()); continue; }
                st.follow[m] = float(std::atof(f[i + 1].c_str()));
            }
            stems.push_back(st);
        } else {
            int e = eventByName(hw[0]);
            if (e < 0) { LOGW("sound: %s:%d: unknown event [%s]", cueFile, b.line, hw[0].c_str()); continue; }
            SoundCue& c = cue[e];
            c = SoundCue{};
            const bool level = e >= kFirstLoopEv;
            c.volume = float(std::atof(get("volume", "1").c_str()));
            c.pitch = float(std::atof(get("pitch", "0").c_str()));
            c.spatial = get("space", "flat") == "3d";
            // Levels loop unless told not to ("loop = no": once each time the level rises from silence). One-shots
            // never loop: nothing would stop them.
            c.loop = level ? get("loop", "yes") != "no" : false;
            if (!level && yes(get("loop", "no"))) LOGW("sound: %s:%d: [%s] is a one-shot; it cannot loop", cueFile, b.line, hw[0].c_str());
            c.duck = std::clamp(float(std::atof(get("duck", "0").c_str())), 0.f, 1.f);
            c.rolloff = float(std::atof(get("rolloff", "0.6").c_str()));
            c.nearDist = std::max(0.02f, float(std::atof(get("near", "0.25").c_str())));
            std::vector<std::string> files = words(get("files"));
            if (files.empty()) continue;   // listed but no file yet: the procedural sound stays
            std::string st = get("stream", "auto");
            bool stream = level && c.loop && (st == "yes" || (st == "auto" && seconds(files[0]) > kStreamOver));
            if (stream) {
                if (files.size() > 1) LOGW("sound: %s:%d: [%s] streams, so only its first file is used", cueFile, b.line, hw[0].c_str());
                c.stream = openStream(files[0], true);
            } else {
                for (const std::string& f : files) {
                    int k = loadClip(f);
                    if (k >= 0) c.clips.push_back(k);
                }
            }
            c.present = c.stream >= 0 || !c.clips.empty();
            if (!c.present) continue;
            // What it silences: itself by default, or a list, or "none".
            std::vector<std::string> rep = words(get("replaces", "self"));
            for (const std::string& r : rep) {
                if (r == "none") continue;
                int t = r == "self" ? e : eventByName(r);
                if (t < 0) { LOGW("sound: %s:%d: [%s] replaces unknown sound '%s'", cueFile, b.line, hw[0].c_str(), r.c_str()); continue; }
                replaced |= 1u << proceduralOf(t);
            }
        }
    }

    for (size_t i = 0; i < tracks.size(); ++i)
        if (!titleName.empty() && tracks[i].name == titleName) titleTrack = int(i);
    // Stems play in step only if they are the same length.
    for (size_t i = 1; i < stems.size(); ++i)
        if (streams[stems[i].stream]->frames48() != streams[stems[0].stream]->frames48())
            LOGW("sound: stem %s is %lld samples long but %s is %lld: they will drift apart as they loop", stems[i].name.c_str(),
                 (long long)streams[stems[i].stream]->frames48(), stems[0].name.c_str(), (long long)streams[stems[0].stream]->frames48());

    size_t bytes = 0;
    for (const SoundClip& c : clips) bytes += c.pcm.size() * sizeof(float);
    int cues = 0;
    std::string names;
    for (int e = 0; e < kSoundEvents; ++e)
        if (cue[e].present) { ++cues; names += std::string(" ") + soundEventName(SoundEv(e)); }
    LOGI("sound: %s: %d cues (%s), %zu clips decoded (%.1f MB), %zu streams, %zu stems, %d voices", cueFile, cues,
         names.empty() ? " none" : names.c_str() + 1, clips.size(), bytes / 1048576.0, streams.size(), stems.size(), voiceCap);
    return !empty();
}
