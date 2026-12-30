#include "core/audio.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>
#include "core/log.h"
#include "core/sound_bank.h"
#include "core/sound_mixer.h"

struct Audio::VoiceSlot {
    SoundClip clip;
    int serial = 0;
    std::atomic<int> state{0};   // 0 free, 1 pending, 2 playing, 3 done
};

Audio::Audio() : voiceSlots_(std::make_unique<VoiceSlot[]>(kVoiceSlots)) {}
Audio::~Audio() { stop(); }

void Audio::setCues(const SoundCues& c) {
    // Reclaim any finished voice clips and decode a newly requested narration clip on the game thread.
    if (voiceSlots_) {
        for (int i = 0; i < kVoiceSlots; ++i) {
            if (voiceSlots_[i].state.load(std::memory_order_acquire) == 3) {
                voiceSlots_[i].clip = SoundClip{};
                voiceSlots_[i].state.store(0, std::memory_order_release);
            }
        }
        if (c.voiceSerial != voiceReqSerial_) {
            voiceReqSerial_ = c.voiceSerial;
            if (read_ && c.voicePath[0]) {
                int slot = -1;
                for (int i = 0; i < kVoiceSlots; ++i)
                    if (voiceSlots_[i].state.load(std::memory_order_acquire) == 0) { slot = i; break; }
                if (slot >= 0) {
                    std::vector<uint8_t> ogg;
                    std::string resolved = c.voicePath;
                    bool ok = read_(resolved.c_str(), ogg);
                    if (!ok && resolved.rfind("sound/kuro/", 0) == 0) {
                        const size_t slash = resolved.rfind('/');
                        if (slash != std::string::npos && slash > 10) {
                            resolved = "sound/kuro/" + resolved.substr(slash + 1);
                            ok = read_(resolved.c_str(), ogg);
                        }
                    }
                    if (ok) {
                        SoundClip decoded;
                        decoded.path = resolved;
                        if (decodeOggClip(ogg, decoded)) {
                            LOGI("sound: Kuro speaks %s (%.1f s)", resolved.c_str(), float(decoded.frames) / float(kRate));
                            voiceSlots_[slot].clip = std::move(decoded);
                            voiceSlots_[slot].serial = c.voiceSerial;
                            voiceSlots_[slot].state.store(1, std::memory_order_release);
                        }
                    } else {
                        LOGW("sound: Kuro clip %s not found", c.voicePath);
                    }
                }
            }
        }
    }
    slots_[back_] = c;
    back_ = mid_.exchange(back_ | 4, std::memory_order_acq_rel) & 3;
}

void Audio::setVolume(SoundBus b, float v) {
    v = std::clamp(v, 0.f, 1.f);
    (b == SoundBus::Master ? volMaster_ : b == SoundBus::Effects ? volFx_ : volMusic_).store(v);
}
float Audio::volume(SoundBus b) const {
    return (b == SoundBus::Master ? volMaster_ : b == SoundBus::Effects ? volFx_ : volMusic_).load();
}

bool Audio::loadSounds(AssetReader read, const char* cueFile) {
    read_ = read;
    auto bank = std::make_unique<SoundBank>();
    if (!bank->load(read, cueFile)) return false;
    bank_ = std::move(bank);
    mixer_ = std::make_unique<SampleMixer>(*bank_);
    replaced_ = bank_->replaced;
    return true;
}

void Audio::pumpStreams() {
    if (bank_) bank_->pump();
}

void Audio::blip(float freq, float slideTo, float seconds, float level, float noise, float delaySeconds) {
    Blip* b = &blips_[0];
    for (Blip& k : blips_) if (k.env + k.level < b->env + b->level) b = &k;   // the quietest voice gives way
    b->phase = 0;
    b->freq = freq;
    b->slide = std::pow(slideTo / freq, 1.f / (seconds * kRate));
    b->delay = int(delaySeconds * kRate);
    b->level = b->delay > 0 ? level : 0;
    b->env = b->delay > 0 ? 0 : level;
    b->decay = std::pow(0.001f, 1.f / (seconds * kRate));
    b->noise = noise;
}

namespace { inline float smoothstepA(float x) { x = std::clamp(x, 0.f, 1.f); return x * x * (3.f - 2.f * x); } }

void Audio::render(float* out, int frames) {
    // The newest frame of cues from the game.
    if (mid_.load(std::memory_order_acquire) & 4) front_ = mid_.exchange(front_, std::memory_order_acq_rel) & 3;
    const SoundCues& cue = slots_[front_];
    SampleMixer* mx = mixer_.get();
    if (mx && !decoderRun_.load(std::memory_order_relaxed)) bank_->pump();   // offline: decode in step with the render
    const uint32_t rep = replaced_;
    auto own = [rep](SoundEv e) { return !(rep & (1u << int(e))); };   // still the procedural sound's
    // Events since the last block. (The first block only notes where the counters stand.)
    int g = cue.grab, d = cue.drop, t = cue.thud, c = cue.click, p = cue.plop;
    int ch = cue.chime, bl = cue.bloom, mw = cue.meow;
    if (first_) { seenGrab_ = g; seenDrop_ = d; seenThud_ = t; seenClick_ = c; seenPlop_ = p; seenChime_ = ch; seenBloom_ = bl; seenMeow_ = mw; seenVoiceStop_ = cue.voiceStop; first_ = false; }
    auto sample = [&](SoundEv e, int n) { if (mx) mx->trigger(e, n, 0, cue); };
    if (mw != seenMeow_) {
        if (own(SoundEv::Meow)) {
            meow_ = MeowVoice{};
            meow_.t = 0;
            meow_.pitch = std::clamp(cue.meowPitch, 0.6f, 1.6f) * (0.94f + 0.12f * std::fabs(rnd()));
            meow_.dur = (0.50f + 0.22f * std::fabs(rnd())) / std::sqrt(meow_.pitch);
        }
        sample(SoundEv::Meow, mw - seenMeow_);
        seenMeow_ = mw;
    }
    // Soft bells (pure tones, long tails). A visitor: two notes falling a fourth. A bloom: a rising run of four.
    if (ch != seenChime_) {
        if (own(SoundEv::Chime)) { blip(988, 988, 1.3f, 0.10f, 0); blip(740, 740, 1.6f, 0.09f, 0, 0.22f); }
        sample(SoundEv::Chime, ch - seenChime_);
        seenChime_ = ch;
    }
    if (bl != seenBloom_) {
        const float notes[4] = {587, 740, 880, 1175};
        if (own(SoundEv::Bloom))
            for (int k = 0; k < 4; ++k) blip(notes[k], notes[k], 1.5f + 0.2f * k, 0.085f, 0, 0.13f * k);
        sample(SoundEv::Bloom, bl - seenBloom_);
        seenBloom_ = bl;
    }
    if (g != seenGrab_) { if (own(SoundEv::Grab)) blip(880, 620, 0.030f, 0.30f, 0.35f); sample(SoundEv::Grab, g - seenGrab_); seenGrab_ = g; }      // a soft "tk"
    if (d != seenDrop_) { if (own(SoundEv::Drop)) blip(170, 95, 0.085f, 0.40f, 0.50f); sample(SoundEv::Drop, d - seenDrop_); seenDrop_ = d; }       // set down
    if (t != seenThud_) { if (own(SoundEv::Thud)) blip(95, 52, 0.16f, 0.55f, 0.60f); sample(SoundEv::Thud, t - seenThud_); seenThud_ = t; }         // packed sand, the table
    if (c != seenClick_) { if (own(SoundEv::Click)) blip(1500, 1350, 0.022f, 0.22f, 0.10f); sample(SoundEv::Click, c - seenClick_); seenClick_ = c; }  // a button
    if (p != seenPlop_) { if (own(SoundEv::Plop)) blip(520, 260, 0.055f, 0.22f, 0.0f); sample(SoundEv::Plop, p - seenPlop_); seenPlop_ = p; }       // a seed, a drop
    const bool pScrape = own(SoundEv::Scrape), pPour = own(SoundEv::Pour), pSpray = own(SoundEv::Spray);
    const bool pWater = own(SoundEv::Water), pRain = own(SoundEv::Rain), pNight = own(SoundEv::Night), pBell = own(SoundEv::NightBell);
    const bool pPurr = own(SoundEv::Purr);
    const float tPurr = cue.purr;

    const float tScrape = cue.scrape, tPour = cue.pour, tSpray = cue.spray, tWater = cue.water;
    const float tGrit = cue.grit, tMaster = master_.load(), tRain = cue.rain, tNight = cue.night;
    const float tFx = volMaster_.load() * volFx_.load(), tMus = volMaster_.load() * volMusic_.load();
    const float master0 = lvMaster_, fx0 = lvFx_, mus0 = lvMus_;
    const float slow = 1.f - std::exp(-1.f / (0.8f * kRate));
    const float up = 1.f - std::exp(-1.f / (0.012f * kRate)), down = 1.f - std::exp(-1.f / (0.090f * kRate));
    const float twoPi = 6.2831853f;
    for (int n = 0; n < frames; ++n) {
        lvScrape_ += (tScrape - lvScrape_) * (tScrape > lvScrape_ ? up : down);
        lvPour_ += (tPour - lvPour_) * (tPour > lvPour_ ? up : down);
        lvSpray_ += (tSpray - lvSpray_) * (tSpray > lvSpray_ ? up : down);
        lvWater_ += (tWater - lvWater_) * (tWater > lvWater_ ? up : down * 0.5f);
        lvGrit_ += (tGrit - lvGrit_) * down;
        lvMaster_ += (tMaster - lvMaster_) * down;
        lvFx_ += (tFx - lvFx_) * down;
        lvMus_ += (tMus - lvMus_) * down;
        lvRain_ += (tRain - lvRain_) * slow;
        lvNight_ += (tNight - lvNight_) * slow;
        float s = 0;

        // Rain: a soft low hiss with a patter of droplets on top.
        if (lvRain_ > 1e-3f) {
            float x = rnd();
            rLow_ += (x - rLow_) * 0.22f;
            rLow2_ += (rLow_ - rLow2_) * 0.30f;
            if (std::fabs(rnd()) < lvRain_ * 0.0045f) rTick_ = 0.35f + 0.65f * std::fabs(rnd());
            rTick_ *= 0.9965f;
            if (pRain) s += rLow2_ * lvRain_ * 0.30f + (x - rLow_) * rTick_ * lvRain_ * 0.05f;
        }
        // Night: a low wind that swells and falls, and a far-off chime every so often.
        if (lvNight_ > 1e-3f) {
            float x = rnd();
            nLow_ += (x - nLow_) * 0.012f;
            nLow2_ += (nLow_ - nLow2_) * 0.02f;
            nGust_ += (0.5f + 0.5f * rnd() - nGust_) * 0.00002f;
            if (pNight) s += nLow2_ * lvNight_ * (0.6f + 1.8f * nGust_) * 1.1f;
            nBell_ -= 1.f / kRate;
            if (nBell_ <= 0) {
                const float scale[5] = {392, 440, 523, 587, 659};
                float f = scale[int(std::fabs(rnd()) * 4.99f)] * (std::fabs(rnd()) < 0.3f ? 2.f : 1.f);
                if (pBell) blip(f, f, 2.4f, 0.030f * lvNight_, 0);
                else if (mx) mx->trigger(SoundEv::NightBell, 1, n, cue);
                nBell_ = 5.f + 9.f * std::fabs(rnd());
            }
        }

        // Sand moving: band-passed noise, brighter for dry sand, with a grainy flutter in its loudness.
        if (lvScrape_ > 1e-4f && pScrape) {
            float f = 2.f * std::sin(3.14159f * (4200.f - 2700.f * lvGrit_) / kRate);
            float x = rnd();
            sLow_ += f * sBand_;
            float high = x - sLow_ - 0.9f * sBand_;
            sBand_ += f * high;
            flutter_ += (std::fabs(rnd()) - flutter_) * (0.010f + 0.020f * lvGrit_);
            s += (sBand_ * 0.75f + high * 0.25f * (1.f - lvGrit_)) * lvScrape_ * (0.35f + 1.3f * flutter_) * 0.30f;
        }
        // Grains falling: a patter of tiny ticks.
        if ((lvPour_ > 1e-4f || tick_ > 1e-4f) && pPour) {
            if (std::fabs(rnd()) < lvPour_ * 0.012f) tick_ = 0.5f + 0.5f * std::fabs(rnd());
            s += rnd() * tick_ * 0.20f;
            tick_ *= 0.990f;
        }
        // Spray: high hiss.
        if (lvSpray_ > 1e-4f && pSpray) {
            float x = rnd();
            hp_ = 0.72f * (hp_ + x - hpIn_);
            hpIn_ = x;
            s += hp_ * lvSpray_ * 0.16f;
        }
        // Water: a low gurgle whose pitch wanders.
        if (lvWater_ > 1e-4f && pWater) {
            wDrift_ += (rnd() - wDrift_) * 0.0006f;
            wFreq_ += ((650.f + 5200.f * wDrift_) - wFreq_) * 0.002f;
            float f = 2.f * std::sin(3.14159f * std::min(std::max(wFreq_, 250.f), 1500.f) / kRate);
            float x = rnd();
            wLow_ += f * wBand_;
            float high = x - wLow_ - 0.25f * wBand_;
            wBand_ += f * high;
            s += wBand_ * lvWater_ * 0.10f;
        }
        // Kuro's purr: low noise, beaten some 25 times a second; breathing out (1.1 s) it is fuller and a little slower,
        // breathing in (0.8 s) softer and quicker.
        lvPurr_ += (tPurr - lvPurr_) * (tPurr > lvPurr_ ? 1.f / (0.25f * kRate) : 1.f / (0.6f * kRate));
        if (lvPurr_ > 1e-4f && pPurr) {
            purrBreath_ += 1.f / kRate;
            if (purrBreath_ > 1.9f) purrBreath_ -= 1.9f;
            const bool out = purrBreath_ < 1.1f;
            const float u = out ? purrBreath_ / 1.1f : (purrBreath_ - 1.1f) / 0.8f;
            const float swell = std::sin(3.14159f * u);   // each breath rises and falls
            const float rate = out ? 23.5f : 26.5f;
            purrPh_ += rate / kRate;
            if (purrPh_ > 1.f) purrPh_ -= 1.f;
            // A short, rounded pulse each beat (the larynx closing), on a little steady rumble.
            const float pulse = std::pow(std::max(0.f, std::sin(3.14159f * purrPh_)), 6.f);
            const float x = rnd();
            pLow_ += (x - pLow_) * 0.030f;     // ~230 Hz
            pLow2_ += (pLow_ - pLow2_) * 0.045f;
            const float body = pLow2_ * (0.25f + 2.2f * pulse) * (out ? 1.f : 0.62f) * (0.35f + 0.65f * swell);
            s += body * lvPurr_ * 2.6f;
        }
        // Kuro's meow: a buzzing voice (a few harmonics of its pitch) through two resonances that move with the mouth.
        if (meow_.t >= 0) {
            MeowVoice& m = meow_;
            const float u = m.t / m.dur;
            if (u >= 1.f) m.t = -1;
            else {
                // Pitch: up through the first third, then down past where it began ("mi-AOW").
                const float f0 = m.pitch * (u < 0.35f ? 430.f + 260.f * smoothstepA(u / 0.35f) : 690.f - 320.f * smoothstepA((u - 0.35f) / 0.65f));
                m.ph += f0 / kRate;
                if (m.ph > 1.f) m.ph -= 1.f;
                float src = 0;
                for (int k = 1; k <= 7; ++k) src += std::sin(6.2831853f * m.ph * float(k)) / float(k);
                src += rnd() * 0.08f;   // breath
                // The mouth: "ee" (300 / 2300 Hz) opening to "aa" (900 / 1500) at 40%, closing to "oo" (450 / 900).
                const float open = u < 0.4f ? smoothstepA(u / 0.4f) : 1.f - smoothstepA((u - 0.4f) / 0.6f) * 0.85f;
                const float back = smoothstepA(std::max(0.f, (u - 0.45f) / 0.55f));
                const float F1 = (300.f + 600.f * open) * m.pitch, F2 = (2300.f - 800.f * open - 650.f * back) * std::sqrt(m.pitch);
                const float g1 = 2.f * std::sin(3.14159f * std::min(F1, 6000.f) / kRate), g2 = 2.f * std::sin(3.14159f * std::min(F2, 8000.f) / kRate);
                m.lo1 += g1 * m.bd1; const float h1 = src - m.lo1 - 0.22f * m.bd1; m.bd1 += g1 * h1;
                m.lo2 += g2 * m.bd2; const float h2 = src - m.lo2 - 0.30f * m.bd2; m.bd2 += g2 * h2;
                // Soft at the start (it begins with an "m"), full in the middle, trailing off.
                const float env = std::min(1.f, u / 0.08f) * (u < 0.7f ? 1.f : 1.f - (u - 0.7f) / 0.3f) * (0.35f + 0.65f * std::min(1.f, u / 0.18f));
                s += (m.bd1 * 0.55f + m.bd2 * 0.30f) * env * 0.11f;
                m.t += 1.f / kRate;
            }
        }
        // The knocks.
        for (Blip& b : blips_) {
            if (b.delay > 0) { if (--b.delay == 0) { b.env = b.level; b.level = 0; } continue; }
            if (b.env < 1e-4f) continue;
            b.phase += twoPi * b.freq / kRate;
            if (b.phase > twoPi) b.phase -= twoPi;
            b.freq *= b.slide;
            s += (std::sin(b.phase) * (1.f - b.noise) + rnd() * b.noise) * b.env;
            b.env *= b.decay;
        }
        s *= lvMaster_ * lvFx_;
        s = s / (1.f + std::fabs(s));   // never clips
        out[n * 2] = s;
        out[n * 2 + 1] = s;
    }
    // Pick up any newly decoded Kuro voice clip or smooth fade-out request (lock-free).
    if (voiceSlots_) {
        int newest = -1;
        for (int i = 0; i < kVoiceSlots; ++i) {
            if (voiceSlots_[i].state.load(std::memory_order_acquire) != 1) continue;
            if (newest < 0 || voiceSlots_[i].serial > voiceSlots_[newest].serial) {
                if (newest >= 0) voiceSlots_[newest].state.store(3, std::memory_order_release);
                newest = i;
            } else {
                voiceSlots_[i].state.store(3, std::memory_order_release);
            }
        }
        if (newest >= 0) {
            if (voiceStopSlot_ >= 0) { voiceSlots_[voiceStopSlot_].state.store(3, std::memory_order_release); voiceStopSlot_ = -1; }
            if (voiceCur_ >= 0) { voiceStopSlot_ = voiceCur_; voiceStopPos_ = voicePos_; voiceStopFade_ = 1.f; }
            voiceCur_ = newest;
            voicePos_ = 0;
            voiceSlots_[voiceCur_].state.store(2, std::memory_order_relaxed);
        }
        if (cue.voiceStop != seenVoiceStop_) {
            seenVoiceStop_ = cue.voiceStop;
            if (voiceCur_ >= 0) {
                if (voiceStopSlot_ >= 0) voiceSlots_[voiceStopSlot_].state.store(3, std::memory_order_release);
                voiceStopSlot_ = voiceCur_;
                voiceStopPos_ = voicePos_;
                voiceStopFade_ = 1.f;
                voiceCur_ = -1;
            }
        }
    }
    const bool hasVoice = voiceCur_ >= 0 || voiceStopSlot_ >= 0;
    voiceActive_.store(voiceCur_ >= 0, std::memory_order_relaxed);
    if (!mx && !hasVoice) return;

    // The files: placed one-shots and loops, and the music, added on top of the procedural sounds. Their own levels
    // are kept clean (the procedural sounds' soft clip would colour them). The sum goes through a limiter that looks
    // 1 ms ahead, so a pile-up of sounds is turned down smoothly instead of clipping (it does nothing below -2 dBFS),
    // and a soft knee above 0.9 catches anything it misses.
    if (mx) {
        mx->setExternalDuck(voiceCur_ >= 0 ? 0.55f : 0.f);
        mx->render(out, frames, cue, master0 * fx0, lvMaster_ * lvFx_, master0 * mus0, lvMaster_ * lvMus_);
    }
    if (hasVoice) {
        constexpr float kVoiceGain = 0.85f;
        const float vg0 = master0 * fx0 * kVoiceGain, vg1 = lvMaster_ * lvFx_ * kVoiceGain;
        const float dvg = (vg1 - vg0) / float(std::max(1, frames));
        if (voiceStopSlot_ >= 0) {
            const SoundClip& cl = voiceSlots_[voiceStopSlot_].clip;
            const float step = 1.f / (0.06f * float(kRate));
            float vg = vg0;
            for (int n = 0; n < frames && voiceStopPos_ < cl.frames && voiceStopFade_ > 0.f; ++n, ++voiceStopPos_, vg += dvg) {
                const float l = cl.pcm[size_t(voiceStopPos_) * cl.channels];
                const float r = cl.channels > 1 ? cl.pcm[size_t(voiceStopPos_) * cl.channels + 1] : l;
                const float g = vg * voiceStopFade_;
                out[n * 2] += l * g;
                out[n * 2 + 1] += r * g;
                voiceStopFade_ = std::max(0.f, voiceStopFade_ - step);
            }
            if (voiceStopPos_ >= cl.frames || voiceStopFade_ <= 0.f) {
                voiceSlots_[voiceStopSlot_].state.store(3, std::memory_order_release);
                voiceStopSlot_ = -1;
            }
        }
        if (voiceCur_ >= 0) {
            const SoundClip& cl = voiceSlots_[voiceCur_].clip;
            const int fadeIn = int(0.005f * float(kRate));
            float vg = vg0;
            for (int n = 0; n < frames && voicePos_ < cl.frames; ++n, ++voicePos_, vg += dvg) {
                const float fi = voicePos_ < fadeIn ? float(voicePos_) / float(fadeIn) : 1.f;
                const float l = cl.pcm[size_t(voicePos_) * cl.channels];
                const float r = cl.channels > 1 ? cl.pcm[size_t(voicePos_) * cl.channels + 1] : l;
                const float g = vg * fi;
                out[n * 2] += l * g;
                out[n * 2 + 1] += r * g;
            }
            if (voicePos_ >= cl.frames) {
                voiceSlots_[voiceCur_].state.store(3, std::memory_order_release);
                voiceCur_ = -1;
                voiceActive_.store(false, std::memory_order_relaxed);
            }
        }
    }
    const float kCeil = 0.8f;
    const float envRel = std::exp(-1.f / (0.080f * kRate)), att = 1.f - std::exp(-1.f / 8.f);
    const float gainRel = 1.f - std::exp(-1.f / (0.120f * kRate));
    for (int n = 0; n < frames; ++n) {
        float l = out[n * 2], r = out[n * 2 + 1];
        limEnv_ = std::max(std::max(std::fabs(l), std::fabs(r)), limEnv_ * envRel);
        float want = limEnv_ > kCeil ? kCeil / limEnv_ : 1.f;
        limGain_ += (want - limGain_) * (want < limGain_ ? att : gainRel);
        if (limGain_ > 0.99999f && want >= 1.f) limGain_ = 1.f;
        float* d = &limLine_[limPos_ * 2];
        float dl = d[0], dr = d[1];
        d[0] = l; d[1] = r;
        limPos_ = (limPos_ + 1) % kLookahead;
        out[n * 2] = dl * limGain_;
        out[n * 2 + 1] = dr * limGain_;
        limMin_ = std::min(limMin_, limGain_);
    }
    for (int i = 0; i < frames * 2; ++i) {
        float x = out[i], a = std::fabs(x);
        if (a > 0.9f) { out[i] = std::copysign(0.9f + 0.1f * std::tanh((a - 0.9f) * 10.f), x); ++kneeHits_; }
    }
}

#if defined(__ANDROID__)
#include <aaudio/AAudio.h>

namespace {
aaudio_data_callback_result_t audioCallback(AAudioStream*, void* user, void* data, int32_t frames) {
    static_cast<Audio*>(user)->render(static_cast<float*>(data), frames);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}
}  // namespace

bool Audio::start() {
    if (stream_) return true;
    AAudioStreamBuilder* b = nullptr;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) { LOGW("Audio: no stream builder"); return false; }
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setChannelCount(b, 2);
    AAudioStreamBuilder_setSampleRate(b, kRate);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_GAME);
    AAudioStreamBuilder_setDataCallback(b, audioCallback, this);
    AAudioStream* s = nullptr;
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &s);
    AAudioStreamBuilder_delete(b);
    if (r != AAUDIO_OK || !s) { LOGW("Audio: could not open a stream (%s)", AAudio_convertResultToText(r)); return false; }
    if (AAudioStream_getFormat(s) != AAUDIO_FORMAT_PCM_FLOAT || AAudioStream_getChannelCount(s) != 2) {
        LOGW("Audio: the device would not give float stereo");
        AAudioStream_close(s);
        return false;
    }
    r = AAudioStream_requestStart(s);
    if (r != AAUDIO_OK) { LOGW("Audio: could not start (%s)", AAudio_convertResultToText(r)); AAudioStream_close(s); return false; }
    stream_ = s;
    LOGI("Audio: %d Hz, %d frames a burst", AAudioStream_getSampleRate(s), AAudioStream_getFramesPerBurst(s));
    startDecoder();
    return true;
}

void Audio::stop() {
    stopDecoder();
    if (!stream_) return;
    AAudioStream* s = static_cast<AAudioStream*>(stream_);
    stream_ = nullptr;
    AAudioStream_requestStop(s);
    AAudioStream_close(s);
}
#elif defined(__APPLE__)
// The macOS desktop preview: the default output AudioUnit, fed float stereo at kRate (it converts to the device's rate).
#include <AudioToolbox/AudioToolbox.h>

namespace {
OSStatus audioCallback(void* user, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames, AudioBufferList* io) {
    static_cast<Audio*>(user)->render(static_cast<float*>(io->mBuffers[0].mData), int(frames));
    return noErr;
}
}  // namespace

bool Audio::start() {
    if (stream_) return true;
    AudioComponentDescription desc = {};
    desc.componentType = kAudioUnitType_Output;
    desc.componentSubType = kAudioUnitSubType_DefaultOutput;
    desc.componentManufacturer = kAudioUnitManufacturer_Apple;
    AudioComponent comp = AudioComponentFindNext(nullptr, &desc);
    AudioUnit unit = nullptr;
    if (!comp || AudioComponentInstanceNew(comp, &unit) != noErr) { LOGW("Audio: no default output unit"); return false; }
    AudioStreamBasicDescription fmt = {};
    fmt.mSampleRate = kRate;
    fmt.mFormatID = kAudioFormatLinearPCM;
    fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;   // interleaved L R
    fmt.mChannelsPerFrame = 2;
    fmt.mBitsPerChannel = 32;
    fmt.mFramesPerPacket = 1;
    fmt.mBytesPerFrame = fmt.mBytesPerPacket = 8;
    AURenderCallbackStruct cb = {audioCallback, this};
    OSStatus r = AudioUnitSetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &fmt, sizeof(fmt));
    if (r == noErr) r = AudioUnitSetProperty(unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof(cb));
    if (r == noErr) r = AudioUnitInitialize(unit);
    if (r == noErr) r = AudioOutputUnitStart(unit);
    if (r != noErr) { LOGW("Audio: could not start the output unit (%d)", int(r)); AudioComponentInstanceDispose(unit); return false; }
    stream_ = unit;
    LOGI("Audio: CoreAudio default output, %d Hz float stereo", kRate);
    startDecoder();
    return true;
}

void Audio::stop() {
    stopDecoder();
    if (!stream_) return;
    AudioUnit unit = static_cast<AudioUnit>(stream_);
    stream_ = nullptr;
    AudioOutputUnitStop(unit);
    AudioUnitUninitialize(unit);
    AudioComponentInstanceDispose(unit);
}
#else
bool Audio::start() { return false; }   // the desktop preview renders to a file instead (--wav)
void Audio::stop() { stopDecoder(); }
#endif

// With a device, streamed files are decoded on their own thread, kept about half a second ahead of the mixer.
void Audio::startDecoder() {
    if (decoder_ || !bank_ || bank_->streams.empty()) return;
    decoderRun_.store(true);
    decoder_ = new std::thread([this] {
        while (decoderRun_.load(std::memory_order_relaxed)) {
            bank_->pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    });
}

void Audio::stopDecoder() {
    if (!decoder_) return;
    decoderRun_.store(false);
    auto* t = static_cast<std::thread*>(decoder_);
    t->join();
    delete t;
    decoder_ = nullptr;
}
