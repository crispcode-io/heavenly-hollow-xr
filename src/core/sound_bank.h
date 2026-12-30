// The sound files the game knows about, read once at start-up from a cue file (assets/sound/cues.txt; the format is
// documented at the top of that file and in docs/SOUND.md).
//  - Short sounds are decoded whole at load, to 48 kHz float.
//  - Music stems and long loops stream: the OGG stays compressed in memory and a decoder (its own thread, or the
//    offline render loop) keeps a ring a fraction of a second ahead of the mixer.
// Nothing here allocates or locks once loaded, on the audio thread's side.
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "core/audio.h"

struct SoundClip {
    std::vector<float> pcm;   // interleaved, 48 kHz
    int channels = 1, frames = 0;
    std::string path;
};

// Decodes an OGG Vorbis byte buffer to 48 kHz interleaved float PCM (used by SoundBank and on-demand voice clips).
bool decodeOggClip(const std::vector<uint8_t>& ogg, SoundClip& out);

// One OGG file played as it decodes. Single producer (decoder) / single consumer (audio thread) ring of stereo
// frames at 48 kHz. Looping streams go round seamlessly: the decoder seeks back to the start at the end of the file
// and carries straight on, so the seam is wherever the file's own samples meet.
class SoundStream {
public:
    static constexpr uint32_t kRingFrames = 1u << 15;   // 0.68 s
    ~SoundStream();
    bool open(std::vector<uint8_t>&& ogg, bool loop, const std::string& path);
    int channels() const { return channels_; }
    int fileRate() const { return rate_; }
    int64_t frames48() const { return frames48_; }   // length at 48 kHz
    const std::string& path() const { return path_; }

    // Audio thread.
    uint32_t ready() const { return w_.load(std::memory_order_acquire) - r_.load(std::memory_order_relaxed); }
    int read(float* stereo, int frames);   // takes up to `frames`, returns how many
    bool ended() const { return ended_.load(std::memory_order_acquire) && ready() == 0; }
    // Decoder side.
    void pump();
    uint64_t decodedFrames() const { return decoded_; }

private:
    bool decodeMore();   // refills in_ from the file; false at the end of a one-shot file
    std::vector<uint8_t> ogg_;
    void* dec_ = nullptr;   // stb_vorbis*
    int channels_ = 0, rate_ = 0;
    int64_t frames48_ = 0;
    bool loop_ = true;
    std::string path_;
    std::vector<float> ring_ = std::vector<float>(size_t(kRingFrames) * 2);
    std::atomic<uint32_t> w_{0}, r_{0};
    std::atomic<bool> ended_{false};
    // Decoder state (decoder side only).
    std::vector<float> raw_;  // straight from the decoder, in the file's channels
    std::vector<float> in_;   // decoded frames, stereo, at the file's rate
    int inPos_ = 0, inLen_ = 0;
    double phase_ = 0;        // resampler position between hist_[1] and hist_[2]
    float hist_[4][2] = {};
    bool primed_ = false;
    uint64_t decoded_ = 0;
};

// What the music follows. Every stem's level is base + the sum of (weight x input), clamped to 0..1, then faded.
enum class MusicIn : uint8_t {
    Always,    // 1
    Playing,   // the garden is in play
    Day, Night, Dawn, Dusk,          // time of day (dawn and dusk are bumps round 6:00 and 19:30)
    Rain, Clear, Overcast,           // weather
    Work,      // the player working the ground (scrape and pour, held a few seconds)
    Bloom,     // a spirit has just bloomed (1, fading over ~12 s)
    Visitor,   // someone has just wandered in (1, fading over ~8 s)
    Count
};
constexpr int kMusicIns = int(MusicIn::Count);
const char* musicInName(MusicIn m);

struct SoundCue {
    bool present = false;          // has at least one file that loaded
    std::vector<int> clips;        // decoded variants (indices into SoundBank::clips)
    int stream = -1;               // or one streamed file (loops only)
    float volume = 1;
    float pitch = 0;               // random spread, +- semitones
    bool spatial = false;          // placed where it happens (else flat, in both ears)
    bool loop = false;             // levels (scrape .. night) always loop
    float duck = 0;                // how far the music dips under it, 0..1
    float rolloff = 0.6f;          // distance roll-off (placed cues): gain = 1 / (1 + rolloff * (d - near) / near)
    float nearDist = 0.25f;        // full loudness inside this distance (m)
};

// A track of the playlist (2026-11-20): whole pieces of music of any length, played one after another with a pause
// between them, in shuffled order, never the same one twice running. Unlike stems they do not play together.
struct SoundTrack {
    std::string name;
    int stream = -1;     // a looping stream: one full pass is read, then the playlist moves on, and the stream is left
                         // holding its own start for the next time it comes round
    float volume = 1;
};

struct SoundStem {
    std::string name;
    int stream = -1;
    float volume = 1, base = 0, fade = 8;   // fade: seconds to settle on a new level
    float follow[kMusicIns] = {};
};

class SoundBank {
public:
    std::vector<SoundClip> clips;
    std::vector<std::unique_ptr<SoundStream>> streams;
    SoundCue cue[kSoundEvents];
    std::vector<SoundStem> stems;
    std::vector<SoundTrack> tracks;
    float trackGap = 5;           // seconds of quiet between playlist tracks
    int titleTrack = -1;          // the track that plays first, under the main menu ([music] title = name)
    int voiceCap = 16;            // one-shots heard at once; more steal the quietest
    float musicVolume = 1;
    uint32_t replaced = 0;        // procedural sounds taken over (bit per SoundEv)
    static constexpr int kMaxStems = 8;

    // Reads the cue file and every file it names; logs what it found. False if nothing usable was named.
    bool load(AssetReader read, const char* cueFile);
    void pump() { for (auto& s : streams) s->pump(); }
    bool empty() const;
};
