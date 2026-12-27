// personarm_ctr run's sound output (main.cpp), apart so its teardown is tested (tests/unit/test_ctr_teardown.cpp).
#pragma once
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

#ifdef PRM_HAVE_SDL3
#include <SDL3/SDL.h>
#endif

#include "ctr/audio/dsp_hle.h"

namespace personarm::ctr {

// Where the game's sound goes: a WAV file (--dump-audio) and the speakers (SDL, which resamples to the device's
// rate). Without --mute and with a device, the run is paced by the sound, a tenth of a second ahead at most.
class AudioOut {
public:
    bool Open(const std::string& wav, bool mute, float volume) {
        if (!wav.empty()) {
            wav_ = std::fopen(wav.c_str(), "wb");
            if (!wav_) return false;
            Header(0);
        }
#ifdef PRM_HAVE_SDL3
        if (!mute && SDL_Init(SDL_INIT_AUDIO)) {
            const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, int(audio::kSampleRate)};
            stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
            gain_ = volume;
            if (stream_) { SDL_SetAudioStreamGain(stream_, volume); SDL_ResumeAudioStreamDevice(stream_); }
            else std::cerr << "no sound: " << SDL_GetError() << "\n";
        }
#else
        (void)mute; (void)volume;
#endif
        return true;
    }
    void Put(std::vector<int16_t>& pcm) {
        if (wav_ && !pcm.empty()) { std::fwrite(pcm.data(), 2, pcm.size(), wav_); bytes_ += uint32_t(pcm.size() * 2); }
#ifdef PRM_HAVE_SDL3
        fed_ = !pcm.empty();
        if (stream_ && fed_) {
            SDL_PutAudioStreamData(stream_, pcm.data(), int(pcm.size() * 2));
            for (int i = 0; i < 1000 && SDL_GetAudioStreamQueued(stream_) > int(audio::kSampleRate) * 4 / 10; ++i) SDL_Delay(1);
        }
#endif
        pcm.clear();
    }
    // the speakers have less than `seconds` of the game's sound left to play; false muted, or when the last frame
    // brought none (the DSP not started, the pause menu)
    bool Short(double seconds) const {
#ifdef PRM_HAVE_SDL3
        return stream_ && fed_ && SDL_GetAudioStreamQueued(stream_) < int(seconds * audio::kSampleRate) * 4;
#else
        (void)seconds;
        return false;
#endif
    }
    void Gain(float g) {  // the pause menu: 0 while it is open, its Volume after
#ifdef PRM_HAVE_SDL3
        if (stream_ && g != gain_) SDL_SetAudioStreamGain(stream_, g);
#endif
        gain_ = g;
    }
    ~AudioOut() {
        if (wav_) { std::fseek(wav_, 0, SEEK_SET); Header(bytes_); std::fclose(wav_); }
#ifdef PRM_HAVE_SDL3
        // its own subsystem only: SDL_Quit would also close a window still open (a run that ends early) under the
        // GPU renderer and the video code that free it after
        if (stream_) { SDL_DestroyAudioStream(stream_); SDL_QuitSubSystem(SDL_INIT_AUDIO); }
#endif
    }

private:
    void Header(uint32_t data) {  // RIFF WAVE, PCM 16-bit stereo at the DSP's rate
        auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, wav_); };
        auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, wav_); };
        std::fwrite("RIFF", 1, 4, wav_); u32(36 + data); std::fwrite("WAVEfmt ", 1, 8, wav_);
        u32(16); u16(1); u16(2); u32(audio::kSampleRate); u32(audio::kSampleRate * 4); u16(4); u16(16);
        std::fwrite("data", 1, 4, wav_); u32(data);
    }
    FILE* wav_ = nullptr;
    uint32_t bytes_ = 0;
    float gain_ = 1.0f;
#ifdef PRM_HAVE_SDL3
    SDL_AudioStream* stream_ = nullptr;
    bool fed_ = false;
#endif
};

} // namespace personarm::ctr
