// The end of each frame's sound cues: where the listener is, where the ambient sounds come from, and what the music
// follows (core/audio.h). Kept in its own file so these few lines cannot change how the compiler rounds the rest of
// Game::update: with no sound files the game must sound exactly as it did, sample for sample.
#include "game/game.h"

void Game::soundFrame(const FrameInput& in) {
    sound.head = in.head;
    sound.hour = timeOfDay;
    sound.dark = nightAmount();
    sound.overcast = weather.overcast;
    sound.playing = phase == Phase::Playing;
    sound.place(SoundEv::Rain, simToWorld({kW * 0.5f, 0.05f, kD * 0.5f}));   // rain is heard from the garden
    // A visitor's arrival chime is heard from the newest visitor.
    if (sound.placedAt[int(SoundEv::Chime)] != sound.chime && !visitors.list.empty()) {
        sound.at[int(SoundEv::Chime)] = simToWorld(visitors.list.back().p);
        sound.placedAt[int(SoundEv::Chime)] = sound.chime;
    }
}
