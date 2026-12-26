#pragma once

// The 3DS audio DSP at a high level (docs/CTR_AUDIO.md): what its firmware does each audio frame of 160 samples at
// 32728 Hz, given DSP RAM. It reads the shared region the title wrote last (the one with the newer frame counter),
// plays the 24 voices' buffers (PCM8, PCM16, ADPCM; queued, embedded and looping), writes their statuses to the
// other region, mixes them into the three intermediate mixes, hands mixes 1 and 2 to the title when it asks for
// them (its own effects) and writes the final stereo frame. Behaviour follows Zakuro's DSP (fearkov, MIT, see
// THIRD_PARTY_NOTICES.md), the runtime whose traces ours is compared with. No SDL, no runtime: tests drive it alone.

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace personarm::ctr {
class StateIo;
}

namespace personarm::ctr::audio {

constexpr int kVoices = 24;
constexpr int kFrameSamples = 160;
constexpr uint32_t kSampleRate = 32728;

/// Where the firmware's structures are, as DSP data-memory word addresses (the reply to the audio pipe's
/// initialize), and where those are in DSP RAM: data memory starts 0x40000 bytes in, region 1 0x20000 after 0.
namespace layout {
constexpr uint16_t kFrameCounter = 0xBFFF, kSourceConfigurations = 0x9E92, kSourceStatuses = 0x8680,
                   kAdpcmCoefficients = 0xA792, kDspConfiguration = 0x9430, kDspStatus = 0x8400,
                   kFinalSamples = 0x8540, kIntermediateMixSamples = 0x9492, kCompressor = 0x8710, kDspDebug = 0x8410;
constexpr uint16_t kAll[15] = {kFrameCounter, kSourceConfigurations, kSourceStatuses, kAdpcmCoefficients,
                               kDspConfiguration, kDspStatus, kFinalSamples, kIntermediateMixSamples, kCompressor,
                               kDspDebug, 0xA912, 0xAA12, 0xAAD2, 0xAC52, 0xAC5C};
constexpr uint32_t kRegionStride = 0x20000;
constexpr uint32_t Offset(uint16_t word, uint32_t region = 0) { return 0x40000 + uint32_t(word) * 2 + region * kRegionStride; }
} // namespace layout

using Frame = std::array<std::array<int16_t, 2>, kFrameSamples>;
/// One intermediate mix: four channels (left, right, back left, back right), one after the other.
using QuadFrame = std::array<std::array<int32_t, kFrameSamples>, 4>;
/// The bytes at a physical address, `size` of them in one piece, or null (where voices read their samples).
using SampleMemory = std::function<const uint8_t*(uint32_t paddr, uint32_t size)>;

/// The region (0 or 1) the title wrote last, from the two frame counters, allowing for their wrapping around.
int CurrentRegion(const uint8_t* dsp_ram);
/// GC ADPCM (8-byte frames: a header, 14 4-bit samples), `count` samples on from `history` (last, one before),
/// which is left where the decoding ended.
void DecodeAdpcm(const uint8_t* data, size_t bytes, size_t count, const int16_t coefficients[16], int16_t history[2],
                 std::vector<int16_t>* out);

class Dsp {
public:
    Dsp();
    /// The firmware starting afresh (initialize on the audio pipe).
    void Reset();
    /// Save states (src/ctr/state.h): every voice where it is, the mixer.
    void Serialize(StateIo& io);
    /// One audio frame on `dsp_ram` (0x80000 bytes); returns what the speakers play.
    Frame Tick(uint8_t* dsp_ram, const SampleMemory& memory);

    enum class Format : uint8_t { Pcm8, Pcm16, Adpcm };
    enum class Interpolation : uint8_t { Polyphase, Linear, None };
    struct Buffer {
        uint32_t address = 0, length = 0, play_position = 0;
        Format format = Format::Pcm16;
        bool stereo = false, looping = false, from_queue = false, has_played = false, has_adpcm = false;
        uint16_t id = 0;
        int16_t adpcm[2] = {};  // the history to start from, when has_adpcm
    };
    struct Voice {
        bool enabled = false, stereo = false, playing = false, buffer_update = false, ran_out_at_frame_end = false;
        uint16_t sync_count = 0, current_buffer_id = 0, last_buffer_id = 0;
        double rate = 1.0, fraction = 0.0;
        Format format = Format::Pcm16;
        Interpolation interpolation = Interpolation::Polyphase;
        bool simple_on = false, biquad_on = false;
        int32_t simple_b0 = 1 << 15, simple_a1 = 0, simple_y1[2] = {};
        int32_t biquad_b[3] = {1 << 14, 0, 0}, biquad_a[2] = {}, biquad_x[2][2] = {}, biquad_y[2][2] = {};
        float gain[3][4] = {};
        float ramp[3][4] = {};
        bool ramping[3] = {};
        int16_t coefficients[16] = {};
        int16_t history[2] = {};
        std::vector<Buffer> queue;
        Buffer current;
        std::vector<int16_t> decoded;  // the ADPCM buffer being played, decoded when it started
        uint32_t remaining = 0, length = 0, position = 0;
        Frame frame{};
    };
    const Voice& voice(int i) const { return voices_[size_t(i)]; }

private:
    void ParseConfig(Voice& v, uint8_t* ram, uint32_t base, uint32_t coefficients);
    void ParseMixerConfig(uint8_t* ram, uint32_t base);
    bool Dequeue(Voice& v, const SampleMemory& memory);
    void PlayFrame(Voice& v, const SampleMemory& memory);
    int PlayBuffer(Voice& v, const SampleMemory& memory, int output);
    void MixInto(Voice& v, std::array<QuadFrame, 3>& mixes);

    std::array<Voice, kVoices> voices_;
    float volume_[3] = {};        // master, then the two aux returns
    bool aux_[2] = {};            // mixes 1 and 2 go through the title (its effects) first
    bool mono_ = false;
    std::array<QuadFrame, 3> mixes_{};
};

} // namespace personarm::ctr::audio
