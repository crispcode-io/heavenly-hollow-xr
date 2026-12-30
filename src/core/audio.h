// Sound. Two layers share one output:
//  - the procedural mixer: noise and a few sine blips, with no audio files. The game says what is going on each
//    frame (SoundCues); the mixer turns that into sand hiss, falling grains, spray, water and the small knocks of
//    picking things up and putting them down. With bare hands there is no vibration to feel, so this is most of what
//    makes the sand feel touched.
//  - the sample mixer (core/sound_mixer.h): OGG files listed in a cue file (assets/sound/cues.txt), placed in space
//    round the listener's head, and a music bed of stems that follows the time of day, the weather and the player.
// An event with a file replaces its procedural sound; an event without one keeps it. With no files at all the game
// sounds exactly as the procedural mixer alone.
#pragma once
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include "core/assets.h"
#include "core/math.h"

// Every event and level the game can make a sound for. The names in cues.txt are in soundEventName().
enum class SoundEv : uint8_t {
    Grab, Drop, Thud, Click, Plop, Chime, Bloom, NightBell, Meow,   // one-shots
    Scrape, ScrapeWet, Pour, Spray, Water, Rain, Night, Purr,       // levels: played as loops whose loudness follows the level
    Count
};
constexpr int kSoundEvents = int(SoundEv::Count);
constexpr int kFirstLoopEv = int(SoundEv::Scrape);
const char* soundEventName(SoundEv e);

// What the game wants heard. Levels are 0..1 for this frame (the mixer smooths them); the counters only ever go up,
// one per event.
struct SoundCues {
    float scrape = 0;     // sand being pushed, dug or raked
    float grit = 0.3f;    // what it is: 0 dry sand (bright hiss) .. 1 wet sand or soil (dull crunch)
    float pour = 0;       // grains falling and landing
    float spray = 0;      // the spray bottle
    float water = 0;      // water stirred or splashing
    int grab = 0, drop = 0, thud = 0, click = 0, plop = 0;
    float rain = 0;       // rain falling on the garden, 0 dry .. 1 heavy
    float night = 0;      // the night's hush: low wind and, now and then, a far-off chime
    int chime = 0, bloom = 0;   // a visitor wanders in; a spirit blooms
    int meow = 0;         // Kuro speaks up (a pet begins after a while, a nose is touched)
    float purr = 0;       // Kuro purring while he is stroked, 0 .. 1
    float meowPitch = 1;  // how high the next meow is (a content chirp is higher, a sleepy one lower)

    // Where things are, in world space (metres). The listener is the head; a sound is heard from where it last
    // happened. A one-shot counts as placed only if its latest event came through hit(), so a plain ++counter is
    // heard flat in both ears. Whether a cue is placed at all is up to cues.txt ("space = 3d").
    Pose head;
    vec3 at[kSoundEvents];
    int placedAt[kSoundEvents] = {};   // the counter value hit() last placed (one-shots); 1 = has a place (levels)
    void hit(SoundEv e, vec3 worldPos) {
        if (int* n = counter(e)) { ++*n; at[int(e)] = worldPos; placedAt[int(e)] = *n; }
    }
    void place(SoundEv e, vec3 worldPos) { at[int(e)] = worldPos; placedAt[int(e)] = 1; }
    int count(SoundEv e) const { const int* n = const_cast<SoundCues*>(this)->counter(e); return n ? *n : 0; }
    int* counter(SoundEv e) {
        switch (e) {
            case SoundEv::Grab: return &grab; case SoundEv::Drop: return &drop; case SoundEv::Thud: return &thud;
            case SoundEv::Click: return &click; case SoundEv::Plop: return &plop; case SoundEv::Chime: return &chime;
            case SoundEv::Bloom: return &bloom; case SoundEv::Meow: return &meow; default: return nullptr;
        }
    }

    // What the music follows (core/sound_mixer.h, MusicIn).
    float hour = 10.5f;     // time of day
    float dark = 0;         // 0 day .. 1 night
    float overcast = 0.5f;  // cloud
    bool playing = false;   // the garden is built and in play (not placing the table)

    // Spoken narration (Kuro): one voice clip at a time, streamed/decoded on demand on the game thread and mixed
    // lock-free on the audio thread with music ducking. Unused (voiceSerial == 0) leaves all output bit-identical.
    int voiceSerial = 0, voiceStop = 0;
    char voicePath[80] = {};
    void speak(const char* path) {
        if (!path || !path[0]) return;
        std::snprintf(voicePath, sizeof(voicePath), "%s", path);
        ++voiceSerial;
    }
    void hushVoice() { ++voiceStop; }
};

enum class SoundBus { Master, Effects, Music };

class SoundBank;
class SampleMixer;

class Audio {
public:
    static constexpr int kRate = 48000;
    Audio();
    ~Audio();
    void setCues(const SoundCues& c);              // from the game thread, once a frame
    void setMaster(float v) { master_.store(v); }  // 0 mutes (app not in focus); smoothed
    // The player's volumes, 0..1 each (a settings panel calls these). Effects covers the procedural sounds and every
    // cue; music the stems. Master scales both.
    void setVolume(SoundBus b, float v);
    float volume(SoundBus b) const;
    // Reads a cue file (e.g. "sound/cues.txt") and the files it names. Call before start() (or before the first
    // render() offline); returns false, and keeps the procedural sounds, if the file is missing or names nothing.
    bool loadSounds(AssetReader read, const char* cueFile);
    void render(float* stereo, int frames);        // interleaved L R; called by the audio device
    bool start();                                  // opens the output device (headset build only)
    void stop();

    // Offline (no device): render() also tops up the streamed files itself, so a WAV render is the same every time.
    // With a device, a decoder thread does it.
    void pumpStreams();
    bool voicePlaying() const { return voiceActive_.load(std::memory_order_relaxed); }
    const SampleMixer* samples() const { return mixer_.get(); }
    SampleMixer* samples() { return mixer_.get(); }
    // With files loaded: the most the limiter has turned the sum down (1 = never), and samples the soft knee touched.
    float limiterMin() const { return limMin_; }
    int kneeHits() const { return kneeHits_; }
    static constexpr int kLookahead = 48;   // the limiter's look-ahead (1 ms; only with files loaded)

private:
    struct Blip { float phase = 0, freq = 0, slide = 1, env = 0, decay = 0, noise = 0; int delay = 0; float level = 0; };
    void blip(float freq, float slideTo, float seconds, float level, float noise, float delaySeconds = 0);
    float rnd() {
        seed_ ^= seed_ << 13; seed_ ^= seed_ >> 17; seed_ ^= seed_ << 5;
        return float(int32_t(seed_)) * (1.f / 2147483648.f);
    }
    // The game's cues reach the audio thread through a triple buffer: the game writes one slot and swaps it in; the
    // audio thread takes the newest whole slot. No locks, nothing lost but stale frames (counters keep events).
    SoundCues slots_[3];
    std::atomic<int> mid_{1};   // slot index, | 4 when it holds a frame the audio thread has not taken
    int back_ = 0, front_ = 2;
    std::atomic<float> master_{1}, volMaster_{1}, volFx_{1}, volMusic_{1};
    int seenGrab_ = 0, seenDrop_ = 0, seenThud_ = 0, seenClick_ = 0, seenPlop_ = 0, seenChime_ = 0, seenBloom_ = 0, seenMeow_ = 0;
    // Kuro's purr and meow, made here when no file stands in for them: a purr is low noise beaten by the larynx some 25
    // times a second, louder breathing out than in; a meow a buzzing voice through two mouth resonances that open
    // "mee" to "aa" and close to "ow" as its pitch rises and falls.
    float lvPurr_ = 0, purrPh_ = 0, purrBreath_ = 0, pLow_ = 0, pLow2_ = 0;
    struct MeowVoice {
        float t = -1, dur = .6f, ph = 0, pitch = 1, gain = 0;
        float lo1 = 0, bd1 = 0, lo2 = 0, bd2 = 0;
    } meow_;
    bool first_ = true;
    // Mixer state (audio thread only).
    uint32_t seed_ = 0x9e3779b9u;
    float lvScrape_ = 0, lvPour_ = 0, lvSpray_ = 0, lvWater_ = 0, lvGrit_ = 0.3f, lvMaster_ = 0, lvFx_ = 1, lvMus_ = 1;
    float sLow_ = 0, sBand_ = 0;        // scrape band-pass
    float flutter_ = 0;                 // its grainy amplitude flutter
    float hp_ = 0, hpIn_ = 0;           // spray high-pass
    float wLow_ = 0, wBand_ = 0, wFreq_ = 700, wDrift_ = 0;   // water band-pass and its wandering centre
    float tick_ = 0;                    // falling-grain ticks
    float lvRain_ = 0, lvNight_ = 0;
    float rLow_ = 0, rLow2_ = 0, rTick_ = 0;        // rain: soft filtered hiss and droplet ticks
    float nLow_ = 0, nLow2_ = 0, nGust_ = 0.5f;     // night wind
    float nBell_ = 6;                               // seconds to the next far-off chime
    Blip blips_[12];
    void* stream_ = nullptr;
    std::unique_ptr<SoundBank> bank_;
    std::unique_ptr<SampleMixer> mixer_;
    uint32_t replaced_ = 0;   // procedural sounds a cue has taken over (bit per SoundEv)
    float limEnv_ = 0, limGain_ = 1, limMin_ = 1;
    float limLine_[kLookahead * 2] = {};
    int limPos_ = 0, kneeHits_ = 0;
    void* decoder_ = nullptr; // the decoder thread (std::thread), with a device
    std::atomic<bool> decoderRun_{false};
    void startDecoder();
    void stopDecoder();

    // On-demand single-voice narration (lock-free on audio thread; decoded and freed on the game thread).
    struct VoiceSlot;
    static constexpr int kVoiceSlots = 4;
    AssetReader read_;
    std::unique_ptr<VoiceSlot[]> voiceSlots_;
    int voiceReqSerial_ = 0;
    int seenVoiceStop_ = 0;
    int voiceCur_ = -1, voiceStopSlot_ = -1;
    int voicePos_ = 0, voiceStopPos_ = 0;
    float voiceStopFade_ = 0;
    std::atomic<bool> voiceActive_{false};
};
