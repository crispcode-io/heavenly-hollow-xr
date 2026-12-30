// "--script kuropet": petting Kuro (2026-11-27, Game::KuroPet, game_kuro_body.cpp). Headless: a garden on the table,
// Kuro on his plank; an open bare hand strokes slowly along his back, rests, then a fingertip touches his nose. Checks
// that he purrs while stroked (and the petting hand feels it), meows hello at the first stroke, turns sleepy-eyed into
// the hand, stops purring a while after, says "mrrp" to the nose, and that a hand only passing by, or a fist, does not
// count. The procedural sound is rendered offline to SANDBOX_WAV (default build/shots/kuropet.wav) to listen to.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "core/audio.h"
#include "core/log.h"
#include "game/game.h"
#include "game/hands.h"
#include "game/demo.h"

namespace {
int gOk = 0, gFailed = 0;
void check(bool ok, const char* what, const std::string& note = {}) {
    LOGI("kuropet: %-6s %s%s%s", ok ? "ok" : "FAILED", what, note.empty() ? "" : ": ", note.c_str());
    (ok ? gOk : gFailed)++;
}
void writeWav(const std::string& path, const std::vector<float>& lr) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    const int rate = Audio::kRate, n = int(lr.size() / 2);
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + n * 4); std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16); u16(1); u16(2); u32(rate); u32(rate * 4); u16(4); u16(16);
    std::fwrite("data", 1, 4, f); u32(n * 4);
    for (float s : lr) { const int v = int(std::max(-1.f, std::min(1.f, s)) * 32000.f); u16(uint16_t(int16_t(v))); }
    std::fclose(f);
}
}  // namespace

int runKuroPetCheck() {
    JobPool pool;
    pool.start(2);
    Game g;
    g.setPlot(0);
    g.freshGarden = true;
    g.init(&pool, true, {{0, .72f, 0}, quat()}, GameMode::Sandbox, Layout::Garden);
    g.daySpeed = 0;
    g.weatherForce = 0;
    g.timeOfDay = 13;
    g.narrationOn = false;   // he stays quiet: the meows are the petting's
    Audio audio;
    std::vector<float> wav, block(size_t(Audio::kRate / 72) * 2);
    FrameInput in;
    in.dt = 1.f / 72;
    const vec3 eye = g.tablePose.transform({0.f, 0.42f, 0.42f});
    float purrMax = 0, purrAfter = 0;
    float buzz = 0;
    auto frame = [&](bool record = true) {
        in.time += in.dt;
        in.head = {eye, lookRotation(normalize(g.kuro.catPose.p - eye))};
        Haptics hp;
        g.update(in, hp);
        g.stepSim(in.dt);
        for (int h = 0; h < 2; ++h) buzz = std::max(buzz, hp.amplitude[h]);
        if (record) {
            audio.setCues(g.sound);
            audio.render(block.data(), int(block.size() / 2));
            wav.insert(wav.end(), block.begin(), block.end());
        }
    };
    for (int f = 0; f < 4000 && g.phase != Phase::Playing; ++f) frame(false);
    for (int f = 0; f < 600 && !g.kuroModelShown(); ++f) frame(false);
    check(g.kuroModelShown(), "Kuro's model sits on his plank beside the garden");
    if (!g.kuroModelShown()) { pool.stop(); LOGI("kuropet: FAILED (%d ok, %d failed)", gOk, gFailed); return 1; }
    for (int f = 0; f < 60; ++f) frame(false);
    const Game::KuroPet& p = g.kuroPet;
    // An open right hand, palm down, fingers along his back.
    auto handAt = [&](vec3 palm, float curlAll) {
        float curl[5] = {curlAll * .6f, curlAll, curlAll, curlAll, curlAll};
        vec3 along = p.head - p.body;
        along.y = 0;
        along = length(along) > 1e-4f ? normalize(along) : vec3(0, 0, -1);
        const vec3 up{0, 1, 0};
        const vec3 x = cross(up, along * -1.f);
        auto sk = makeHand({palm, quatFromBasis(x, up, along * -1.f)}, true, curl);
        HandInput& hi = in.hands[1];
        hi = {};
        hi.valid = hi.bare = true;
        hi.skel = sk;
        hi.grip = gripFromHand(sk, true);
    };
    // 1. A hand passing over him quickly does not count.
    const vec3 over = p.body + vec3(0, p.reach * 0.55f, 0);
    for (int f = 0; f < 40; ++f) { handAt(over + vec3(-0.30f + 0.60f * f / 40.f, 0.04f, 0), 0.05f); frame(); }
    in.hands[1] = {};
    for (int f = 0; f < 30; ++f) frame();
    check(p.pets == 0 && p.purr < 0.05f, "a hand sweeping past him does not count as petting");
    // 2. Slow strokes along his back, head to tail and back, for four seconds.
    const int meowsBefore = p.meows;
    for (int f = 0; f < 290; ++f) {
        const float u = 0.5f + 0.5f * std::sin(f * 0.055f);
        const vec3 at = lerp(p.body, p.head, 0.15f + 0.7f * u) + vec3(0, p.reach * 0.35f, 0);
        handAt(at, 0.08f);
        frame();
        purrMax = std::max(purrMax, p.purr);
    }
    check(p.pets >= 1 && purrMax > 0.6f, "slow strokes along his back make him purr", "purr " + std::to_string(purrMax));
    check(p.meows > meowsBefore, "the first stroke in a while gets a meow of greeting");
    check(buzz > 0.05f, "the petting hand feels the purr", std::to_string(buzz));
    check(g.kuroBody.anim.lidHold >= 0 || g.kuroBody.sleepy < 0, "his eyes go sleepy as he purrs");
    // 3. Let go: the purr fades over a couple of seconds; then a fist moving over him does nothing.
    in.hands[1] = {};
    for (int f = 0; f < 100; ++f) frame();
    purrAfter = p.purr;
    for (int f = 0; f < 140; ++f) frame();
    check(purrAfter > 0.05f && p.purr < 0.02f, "the purr lingers a moment after the hand leaves, then stops",
          std::to_string(purrAfter) + " then " + std::to_string(p.purr));
    const int petsBefore = p.pets;
    for (int f = 0; f < 150; ++f) {
        const float u = 0.5f + 0.5f * std::sin(f * 0.055f);
        handAt(lerp(p.body, p.head, 0.15f + 0.7f * u) + vec3(0, p.reach * 0.35f, 0), 1.f);
        frame();
    }
    check(p.pets == petsBefore, "a closed fist over him is not a stroke");
    in.hands[1] = {};
    for (int f = 0; f < 60; ++f) frame();
    // 4. A fingertip on his nose.
    const int boops = p.boops;
    {
        const vec3 nose = p.head + g.kuroBody.pose.q.rotate({0, 0, 1}) * 0.014f;
        float curl[5] = {0.7f, 0.f, 0.9f, 0.9f, 0.9f};
        const vec3 toward = normalize(g.kuroBody.pose.q.rotate({0, 0, -1}));
        auto sk = makeHand({{}, quatFromBasis(cross(vec3(0, 1, 0), toward), vec3(0, 1, 0), toward)}, true, curl);
        const vec3 off = nose - sk.p[HJ_IndexTip];
        for (auto& j : sk.p) j += off;
        in.hands[1].valid = in.hands[1].bare = true;
        in.hands[1].skel = sk;
        in.hands[1].grip = gripFromHand(sk, true);
        for (int f = 0; f < 40; ++f) frame();
    }
    check(p.boops == boops + 1, "a fingertip on his nose gets a little mrrp");
    in.hands[1] = {};
    for (int f = 0; f < 60; ++f) frame();
    const char* path = std::getenv("SANDBOX_WAV") ? std::getenv("SANDBOX_WAV") : "build/shots/kuropet.wav";
    writeWav(path, wav);
    // The rendered sound: louder while he purred than while he was quiet.
    auto rms = [&](float t0, float t1) {
        const size_t a = size_t(t0 * Audio::kRate) * 2, b = std::min(wav.size(), size_t(t1 * Audio::kRate) * 2);
        double e = 0;
        for (size_t i = a; i < b; ++i) e += double(wav[i]) * wav[i];
        return b > a ? float(std::sqrt(e / double(b - a))) : 0.f;
    };
    const float quiet = rms(0.1f, 0.9f), purring = rms(2.5f, 4.5f);
    check(purring > quiet * 3.f && purring > 0.01f, "the purr is heard", "rms " + std::to_string(quiet) + " quiet, " + std::to_string(purring) + " purring");
    LOGI("kuropet: sound written to %s (%.1f s)", path, float(wav.size() / 2) / Audio::kRate);
    pool.stop();
    LOGI("kuropet: %s (%d ok, %d failed)", gFailed ? "FAILED" : "all passed", gOk, gFailed);
    return gFailed ? 1 : 0;
}
