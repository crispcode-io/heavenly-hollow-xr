// The sample mixer: plays the cue list's files on the audio thread.
//  - One-shots come from a fixed pool of voices. At most bank.voiceCap play at once; one more steals the quietest,
//    which fades out over 8 ms rather than being cut.
//  - Levels (scrape, pour, spray, water, rain, night) are beds: one loop each whose loudness follows the game's level.
//  - Placed cues are heard from where they happen, from the head pose of the latest frame: the near ear louder and
//    sooner (up to 0.66 ms), quieter and duller with distance, a little duller behind. Table-top scale: full loudness
//    within 25 cm, about -9 dB at a metre.
//  - The music bed: stems that loop together, each faded slowly toward a level set by the game's state (MusicIn),
//    dipping under one-shots whose cue asks it to.
// Nothing allocates, locks or waits here once constructed.
#pragma once
#include <cstdint>
#include "core/sound_bank.h"

class SampleMixer {
public:
    static constexpr int kPool = 32;     // voice slots (bank.voiceCap of them may be one-shots in play)
    static constexpr int kBlock = 512;   // render() works in pieces of at most this many frames
    static constexpr int kLine = 64;     // per-voice delay line for the ear-to-ear time difference
    explicit SampleMixer(SoundBank& bank);
    int voiceCap() const { return bank_.voiceCap; }
    const SoundBank& bank() const { return bank_; }

    // Audio thread. An event happened `count` times since the last block; it starts `offset` frames into the next
    // render(). Called for every event, cue or not (the music listens to blooms and visitors).
    void trigger(SoundEv e, int count, int offset, const SoundCues& c);
    // Additional music ducking (0..1) while spoken voice narration is active.
    void setExternalDuck(float d) { extDuck_ = d; }
    // Adds this block into `stereo`. fx and music are the bus gains (volumes x focus) at the block's start and end.
    void render(float* stereo, int frames, const SoundCues& c, float fx0, float fx1, float mu0, float mu1);

    // Written by the audio thread; read them offline, or as a rough display.
    struct Stats {
        int playing = 0, maxPlaying = 0;       // one-shots in play (never above the cap)
        int sounding = 0, maxSounding = 0;     // including ones fading out after being stolen
        int started = 0, steals = 0, cuts = 0; // cuts: a fading voice cut short because every slot was busy
        int repeats = 0;                       // a variant picked twice running (should stay 0)
        int underruns = 0;                     // blocks where a stream had not decoded far enough
        float stem[SoundBank::kMaxStems] = {}; // each stem's level now, 0..1
        int track = -1;                        // the playlist track playing, or -1 in a pause
        float musicIn[kMusicIns] = {};
        float duck = 0;                        // how far the music is dipped now
        int picks[kSoundEvents][8] = {};       // how often each variant was chosen
    } stats;

private:
    struct Space {   // where a voice is heard from, and the filter state that goes with it
        float gL = 1, gR = 1, dL = 0, dR = 0, a = 1, z = 0;
        float line[kLine] = {};
        uint32_t w = 0;
        bool ready = false;
    };
    struct Target { float gL, gR, dL, dR, a; };
    struct Voice {
        enum State : uint8_t { Free, Playing, Stopping } state = Free;
        const SoundClip* clip = nullptr;
        double pos = 0;
        float rate = 1, gain = 1, fade = 1, duck = 0;
        int delay = 0, ev = 0;
        bool spatial = false;
        vec3 at;
        const SoundCue* cue = nullptr;
        Space sp;
    };
    struct Bed {
        float lv = 0;
        double pos = 0;
        int clip = -1, last = -1;
        bool on = false;
        Space sp;
    };
    Target targetFor(const SoundCue& cue, vec3 at, const Pose& head) const;
    // Plays n frames of a clip from `pos` at `rate` into mono_ (or stereo_ when stereo is true); false once it ends.
    int pull(const SoundClip& clip, double& pos, float rate, bool loop, int n, bool stereo);
    void mixFlat(const float* src, bool stereo, int n, float* out, float g0, float g1);
    void mixPlaced(Space& sp, const Target& t, const float* mono, int n, float* out, float g0, float g1);
    int pickVariant(int e, int n);
    void startVoice(int e, const SoundCue& cue, bool placed, vec3 at, int offset, const Pose& head);
    float rnd() {
        seed_ ^= seed_ << 13; seed_ ^= seed_ >> 17; seed_ ^= seed_ << 5;
        return float(int32_t(seed_)) * (1.f / 2147483648.f);
    }
    void renderBlock(float* out, int n, const SoundCues& c, float fx0, float fx1, float mu0, float mu1);

    SoundBank& bank_;
    Voice voices_[kPool];
    Bed beds_[kSoundEvents - kFirstLoopEv];
    int last_[kSoundEvents];
    float stemLv_[SoundBank::kMaxStems] = {};
    // The playlist: which track plays, how far into it, and the quiet before the next.
    int track_ = -1, lastTrack_ = -1;
    int64_t trackPos_ = 0;
    float trackGapLeft_ = 1.5f;
    float trackBuf_[kBlock * 2];
    float duckEnv_ = 0, extDuck_ = 0, workEnv_ = 0, bloomEnv_ = 0, visitorEnv_ = 0;
    uint32_t seed_ = 0x2545f491u;
    float mono_[kBlock];
    float stereo_[kBlock * 2];
    float stemBuf_[SoundBank::kMaxStems][kBlock * 2];
};
