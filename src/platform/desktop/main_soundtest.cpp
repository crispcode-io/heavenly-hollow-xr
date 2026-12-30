// Offline sound render: a scripted session played through the real mixer (procedural sounds, cue list, placed
// sounds, music) with no game and no window, written to a WAV with a log of what the mixer did, for
// tools/sound_test.py to analyse. Same input, same output, every run.
//
//   sandbox_soundtest --cues sound/test/cues.txt --out build/sound/test   (writes test.wav, test_stats.csv, test_marks.csv)
//   sandbox_soundtest --cues none --out build/sound/proc                  (procedural sounds only)
//   options: --block N   frames per audio buffer (default 192, the headset's burst is about this)
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "core/audio.h"
#include "core/log.h"
#include "core/sound_mixer.h"

static bool readDiskAsset(const char* path, std::vector<uint8_t>& out) {
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string dir(exe);
    dir = dir.substr(0, dir.find_last_of("/\\") + 1);
    const char* ups[] = {"", "../", "../../", "../../../"};
    std::vector<std::string> tries;
    for (const char* u : ups) tries.push_back(dir + u + "assets/" + path);
    tries.push_back(std::string("assets/") + path);
    for (const std::string& f : tries) {
        FILE* fp = std::fopen(f.c_str(), "rb");
        if (!fp) continue;
        std::fseek(fp, 0, SEEK_END); long n = std::ftell(fp); std::fseek(fp, 0, SEEK_SET);
        out.resize(size_t(n));
        size_t got = std::fread(out.data(), 1, out.size(), fp);
        std::fclose(fp);
        if (got == out.size()) return true;
    }
    return false;
}

static void writeWavFloat(const std::string& path, const std::vector<float>& lr) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { LOGE("cannot write %s", path.c_str()); return; }
    uint32_t bytes = uint32_t(lr.size() * 4), rate = Audio::kRate, u32;
    uint16_t u16;
    std::fwrite("RIFF", 1, 4, f); u32 = 36 + bytes; std::fwrite(&u32, 4, 1, f); std::fwrite("WAVEfmt ", 1, 8, f);
    u32 = 16; std::fwrite(&u32, 4, 1, f); u16 = 3; std::fwrite(&u16, 2, 1, f); u16 = 2; std::fwrite(&u16, 2, 1, f);   // float, stereo
    std::fwrite(&rate, 4, 1, f); u32 = rate * 8; std::fwrite(&u32, 4, 1, f); u16 = 8; std::fwrite(&u16, 2, 1, f); u16 = 32; std::fwrite(&u16, 2, 1, f);
    std::fwrite("data", 1, 4, f); std::fwrite(&bytes, 4, 1, f); std::fwrite(lr.data(), 4, lr.size(), f);
    std::fclose(f);
}

namespace {
// The script, by section (seconds). Each is written to the marks file so the analysis knows where to look.
struct Mark { float t0, t1; const char* name; };
const Mark kMarks[] = {
    {0.0f, 3.0f, "fallback"},    // a thud and a drop (no file: procedural), grabs, a click, the start of a pour (files)
    {3.0f, 11.0f, "pan"},        // a placed noise loop circling the head at 0.5 m, once in 8 s, from ahead to the right
    {11.0f, 17.0f, "distance"},  // the same loop straight ahead, 10 cm out to 2 m
    {17.0f, 25.0f, "loop"},      // a 0.5 s sine loop (flat): 16 seams; and the 12 s streamed rain loop
    {25.0f, 61.0f, "music"},     // stems following day, rain, work, a bloom, night; two chimes ducking it
    {61.0f, 65.0f, "storm"},     // ten grabs, clicks and plops every frame
    {65.0f, 70.0f, "volume"},    // effects then music turned down, then back up
};
constexpr float kEnd = 71.0f;
}  // namespace

int main(int argc, char** argv) {
    std::string cues = "sound/test/cues.txt", out = "build/sound/test";
    int block = 192;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--cues" && i + 1 < argc) cues = argv[++i];
        else if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if (a == "--block" && i + 1 < argc) block = std::max(16, std::atoi(argv[++i]));
    }
    Audio audio;
    double tl0 = nowSeconds();
    bool loaded = cues != "none" && audio.loadSounds(readDiskAsset, cues.c_str());
    LOGI("soundtest: %s loaded in %.0f ms", loaded ? cues.c_str() : "(procedural only)", (nowSeconds() - tl0) * 1000.0);
    if (const SampleMixer* m = audio.samples()) {
        // What was loaded: length, peak and loudness of every file (the numbers to check new content against).
        for (const SoundClip& cl : m->bank().clips) {
            float pk = 0;
            double ss = 0;
            for (float v : cl.pcm) { pk = std::max(pk, std::fabs(v)); ss += double(v) * v; }
            LOGI("soundtest:   clip %-28s %d ch %7d frames %6.3f s  peak %6.1f dBFS  rms %6.1f dBFS", cl.path.c_str(), cl.channels,
                 cl.frames, cl.frames / double(Audio::kRate), 20 * std::log10(std::max(pk, 1e-9f)),
                 10 * std::log10(std::max(ss / std::max<size_t>(1, cl.pcm.size()), 1e-18)));
        }
        for (const auto& sm : m->bank().streams)
            LOGI("soundtest:   stream %-26s %d ch %7lld frames at 48 kHz (file %d Hz)", sm->path().c_str(), sm->channels(),
                 (long long)sm->frames48(), sm->fileRate());
    }

    const int total = int(kEnd * Audio::kRate);
    std::vector<float> wav(size_t(total) * 2), buf(size_t(block) * 2);
    std::vector<double> mixUs, decUs;
    FILE* st = std::fopen((out + "_stats.csv").c_str(), "w");
    if (st) std::fprintf(st, "t,playing,sounding,steals,stem0,stem1,duck,work,bloom,azimuth,distance\n");
    FILE* mk = std::fopen((out + "_marks.csv").c_str(), "w");
    if (mk) { std::fprintf(mk, "name,t0,t1\n"); for (const Mark& m : kMarks) std::fprintf(mk, "%s,%.3f,%.3f\n", m.name, m.t0, m.t1); }

    SoundCues c;
    c.head = {vec3(0, 1.2f, 0), quat()};   // facing -z
    c.playing = false;
    c.hour = 11.f;
    c.overcast = 0.2f;
    const float frameDt = 1.f / 72.f;
    float nextFrame = 0;
    int frame = 0;
    float az = 0, dist = 0;
    std::vector<float> fireAt;   // one-shot schedule for the fallback section
    float statNext = 0;
    for (int done = 0; done < total; done += block) {
        int n = std::min(block, total - done);
        float t = float(done) / Audio::kRate;
        // One game frame's worth of cues, at 72 Hz.
        while (t >= nextFrame) {
            float tf = nextFrame;
            nextFrame += frameDt;
            ++frame;
            auto once = [&](float at) { return tf <= at && at < tf + frameDt; };
            const vec3 head = c.head.p;
            c.scrape = c.pour = c.spray = c.water = 0;
            c.rain = 0;
            // fallback: procedural thud and drop (no files), sampled grabs (three variants) and a click.
            if (once(0.4f)) ++c.thud;
            if (once(0.9f)) ++c.drop;
            for (float g : {1.3f, 1.6f, 1.9f, 2.2f}) if (once(g)) c.hit(SoundEv::Grab, head + vec3(0.15f, -0.3f, -0.3f));
            if (once(2.6f)) ++c.click;
            // a level cue that does not loop ("loop = no"): pouring starts once, a blip.
            if (tf >= 2.75f && tf < 2.95f) { c.pour = 0.8f; c.place(SoundEv::Pour, head + vec3(0.1f, -0.3f, -0.35f)); }
            // pan: the water loop (a noise loop) circles once, starting straight ahead, turning to the right.
            if (tf >= 3.f && tf < 11.f) {
                az = (tf - 3.f) / 8.f * 6.2831853f;
                dist = 0.5f;
                c.water = 1;
                c.place(SoundEv::Water, head + vec3(std::sin(az) * dist, 0, -std::cos(az) * dist));
            }
            // distance: straight ahead, 0.1 m to 2 m (log sweep).
            if (tf >= 11.f && tf < 17.f) {
                az = 0;
                dist = 0.1f * std::pow(20.f, (tf - 11.f) / 6.f);
                c.water = 1;
                c.place(SoundEv::Water, head + vec3(0, 0, -dist));
            }
            // loop: a sine loop on the spray bed (flat), then the streamed rain bed.
            if (tf >= 17.f && tf < 21.f) c.spray = 1;
            if (tf >= 21.f && tf < 25.f) c.rain = 1;
            // music: in play; day and clear, then rain, then work, then a bloom, then night with chimes.
            if (tf >= 25.f && tf < 61.f) {
                c.playing = true;
                if (tf >= 33.f && tf < 41.f) c.rain = 0.9f;
                if (tf >= 41.f && tf < 47.f) { c.scrape = 0.6f; c.place(SoundEv::Scrape, head + vec3(-0.1f, -0.35f, -0.3f)); }
                if (once(48.f)) ++c.bloom;
                c.dark = smoothstep(52.f, 56.f, tf);
                c.hour = 11.f + 9.f * smoothstep(52.f, 56.f, tf);
                if (once(57.5f) || once(59.5f)) ++c.chime;
            }
            if (tf >= 61.f) { c.playing = false; c.dark = 0; c.hour = 11.f; }
            // storm: ten of each, every frame.
            if (tf >= 61.f && tf < 64.f) {
                for (int k = 0; k < 10; ++k) {
                    c.hit(SoundEv::Grab, head + vec3(0.3f * std::sin(k * 1.3f), -0.3f, -0.4f));
                    ++c.click;
                    c.hit(SoundEv::Plop, head + vec3(-0.2f, -0.3f, -0.3f - 0.05f * k));
                }
            }
            // volume: a grab every half second and the music, effects down at 66 s, music down at 67.5 s, back at 69.
            if (tf >= 65.f && tf < 70.f) {
                c.playing = true;
                if (std::fmod(tf - 65.f, 0.5f) < frameDt) c.hit(SoundEv::Grab, head + vec3(0, -0.3f, -0.3f));
                audio.setVolume(SoundBus::Effects, tf >= 66.f && tf < 69.f ? 0.5f : 1.f);
                audio.setVolume(SoundBus::Music, tf >= 67.5f && tf < 69.f ? 0.25f : 1.f);
            }
            if (tf >= 70.f) c.playing = false;
            audio.setCues(c);
        }
        double a0 = nowSeconds();
        audio.pumpStreams();
        double a1 = nowSeconds();
        audio.render(buf.data(), n);
        double a2 = nowSeconds();
        decUs.push_back((a1 - a0) * 1e6);
        mixUs.push_back((a2 - a1) * 1e6);
        std::memcpy(&wav[size_t(done) * 2], buf.data(), sizeof(float) * 2 * n);
        if (st && t >= statNext) {
            statNext += 0.05f;
            const SampleMixer* m = audio.samples();
            if (m) {
                const auto& s = m->stats;
                std::fprintf(st, "%.3f,%d,%d,%d,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f\n", t, s.playing, s.sounding, s.steals, s.stem[0],
                             s.stem[1], s.duck, s.musicIn[int(MusicIn::Work)], s.musicIn[int(MusicIn::Bloom)], az, dist);
            }
        }
    }
    if (st) std::fclose(st);
    if (mk) std::fclose(mk);
    writeWavFloat(out + ".wav", wav);

    auto summary = [&](std::vector<double> v, const char* what) {
        std::sort(v.begin(), v.end());
        double sum = 0;
        for (double x : v) sum += x;
        LOGI("soundtest: %s per %d-frame buffer (%.2f ms of sound): mean %.1f us, 99%% %.1f us, max %.1f us", what, block,
             block * 1000.0 / Audio::kRate, sum / v.size(), v[size_t(v.size() * 0.99)], v.back());
    };
    summary(mixUs, "mixing");
    if (loaded) summary(decUs, "decoding streams");
    if (const SampleMixer* m = audio.samples()) {
        const auto& s = m->stats;
        LOGI("soundtest: voices: cap %d | most in play at once %d, most sounding (with steal fades) %d | started %d, stolen %d, "
             "fades cut %d | variants repeated back to back %d | stream underruns %d",
             m->voiceCap(), s.maxPlaying, s.maxSounding, s.started, s.steals, s.cuts, s.repeats, s.underruns);
        std::string picks;
        for (int e = 0; e < kSoundEvents; ++e) {
            int any = 0;
            for (int k = 0; k < 8; ++k) any += s.picks[e][k];
            if (!any) continue;
            picks += std::string(" ") + soundEventName(SoundEv(e)) + "[";
            for (int k = 0; k < 8 && s.picks[e][k]; ++k) picks += (k ? "," : "") + std::to_string(s.picks[e][k]);
            picks += "]";
        }
        LOGI("soundtest: variant picks:%s", picks.c_str());
    }
    if (loaded) LOGI("soundtest: limiter: turned the sum down by at most %.1f dB; soft knee touched %d samples",
                     -20 * std::log10(audio.limiterMin()), audio.kneeHits());
    LOGI("soundtest: wrote %s.wav (%.1f s)", out.c_str(), kEnd);
    return 0;
}
