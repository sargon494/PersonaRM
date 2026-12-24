// The audio DSP at a high level (dsp_hle.h, docs/CTR_AUDIO.md). Adapted from Zakuro's DSP voices and mixer
// (crates/zakuro-core/src/services/dsp_voices.rs, dsp_mixer.rs; Copyright (c) fearkov, MIT, see
// THIRD_PARTY_NOTICES.md); structure layouts from 3dbrew.org ("DSP Memory Region").

#include "ctr/audio/dsp_hle.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace personarm::ctr::audio {

namespace {
// a voice configuration's dirty word: which fields the title changed
enum : uint32_t {
    kDirtyFormat = 1u << 0, kDirtyMonoOrStereo = 1u << 1, kDirtyAdpcmCoefficients = 1u << 2,
    kDirtyPartialEmbeddedBuffer = 1u << 3, kDirtyPartialReset = 1u << 4, kDirtyEnable = 1u << 16,
    kDirtyInterpolation = 1u << 17, kDirtyRateMultiplier = 1u << 18, kDirtyBufferQueue = 1u << 19,
    kDirtyPlayPosition = 1u << 21, kDirtyFiltersEnabled = 1u << 22, kDirtySimpleFilter = 1u << 23,
    kDirtyBiquadFilter = 1u << 24, kDirtyGain = 1u << 25 /* one bit per mix */, kDirtySyncCount = 1u << 28,
    kDirtyReset = 1u << 29, kDirtyEmbeddedBuffer = 1u << 30,
};
// offsets into one voice's configuration (192 bytes)
enum : uint32_t {
    kConfigSize = 192, kGain = 0x04, kRateMultiplier = 0x34, kInterpolation = 0x38, kFiltersEnabled = 0x3A,
    kSimpleFilter = 0x3C, kBiquadFilter = 0x40, kBuffersDirty = 0x4A, kBuffers = 0x4C, kBufferSize = 20,
    kEnable = 0xA0, kSyncCount = 0xA2, kPlayPosition = 0xA4, kAddress = 0xAC, kLength = 0xB0, kFlags1 = 0xB4,
    kAdpcmYn = 0xB8, kFlags2 = 0xBC, kBufferId = 0xBE, kStatusSize = 12, kCoefficientsSize = 32,
};
// the DSP configuration's dirty word and fields
enum : uint32_t {
    kMixAuxBusEnable = 1u << 8, kMixMasterVolume = 1u << 16, kMixAuxReturnVolume = 1u << 24, kMixOutputFormat = 1u << 26,
    kMixMasterVolumeAt = 0x04, kMixAuxReturnVolumeAt = 0x08, kMixOutputFormatAt = 0x16, kMixAuxBusEnableAt = 0x28,
    kAuxMixSize = 4 * kFrameSamples * 4,
};
constexpr float kQuickGain = 16384.0f;

uint8_t R8(const uint8_t* m, uint32_t o) { return m[o]; }
uint16_t R16(const uint8_t* m, uint32_t o) { return uint16_t(m[o] | m[o + 1] << 8); }
uint32_t R32(const uint8_t* m, uint32_t o) { return uint32_t(R16(m, o)) | uint32_t(R16(m, o + 2)) << 16; }
uint32_t Dsp32(const uint8_t* m, uint32_t o) { return uint32_t(R16(m, o)) << 16 | R16(m, o + 2); }  // high half first
void W16(uint8_t* m, uint32_t o, uint16_t v) { m[o] = uint8_t(v); m[o + 1] = uint8_t(v >> 8); }
void W32(uint8_t* m, uint32_t o, uint32_t v) { W16(m, o, uint16_t(v)); W16(m, o + 2, uint16_t(v >> 16)); }
void WDsp32(uint8_t* m, uint32_t o, uint32_t v) { W16(m, o, uint16_t(v >> 16)); W16(m, o + 2, uint16_t(v)); }
float F32(uint32_t bits) { float f; std::memcpy(&f, &bits, 4); return std::isfinite(f) ? f : 0.0f; }
int32_t SatI32(float f) { return f >= 2147483647.0f ? INT32_MAX : f <= -2147483648.0f ? INT32_MIN : int32_t(f); }
int16_t Clamp16(int64_t v) { return int16_t(std::clamp<int64_t>(v, -32768, 32767)); }

using Sample = std::array<int16_t, 2>;
Sample Lerp(Sample a, Sample b, double fraction) {
    auto between = [&](int16_t x, int16_t y) { return int16_t(x + (double(y) - x) * fraction); };
    return {between(a[0], b[0]), between(a[1], b[1])};
}

void ResetSimple(Dsp::Voice& v) { v.simple_b0 = 1 << 15; v.simple_a1 = 0; v.simple_y1[0] = v.simple_y1[1] = 0; }
void ResetBiquad(Dsp::Voice& v) {
    v.biquad_b[0] = 1 << 14; v.biquad_b[1] = v.biquad_b[2] = 0; v.biquad_a[0] = v.biquad_a[1] = 0;
    std::memset(v.biquad_x, 0, sizeof v.biquad_x); std::memset(v.biquad_y, 0, sizeof v.biquad_y);
}
} // namespace

int CurrentRegion(const uint8_t* ram) {
    const uint16_t first = R16(ram, layout::Offset(layout::kFrameCounter, 0));
    const uint16_t second = R16(ram, layout::Offset(layout::kFrameCounter, 1));
    if (first == 0xFFFF && second != 0xFFFE) return 1;
    if (second == 0xFFFF && first != 0xFFFE) return 0;
    return first > second ? 0 : 1;
}

void DecodeAdpcm(const uint8_t* data, size_t bytes, size_t count, const int16_t coefficients[16], int16_t history[2],
                 std::vector<int16_t>* out) {
    out->clear();
    out->reserve(count);
    int64_t yn1 = history[0], yn2 = history[1];
    for (size_t f = 0; f < bytes && out->size() < count; f += 8) {
        const uint8_t header = data[f];
        const int64_t scale = int64_t(1) << (header & 0xF);
        const int p = (header >> 4) & 7;
        const int64_t c1 = coefficients[p * 2], c2 = coefficients[p * 2 + 1];
        for (size_t k = 1; k < 8 && f + k < bytes; ++k) {
            for (int nibble : {data[f + k] >> 4, data[f + k] & 0xF}) {
                if (out->size() == count) break;
                const int64_t xn = (nibble >= 8 ? nibble - 16 : nibble) * scale;
                // the sum is floored (an arithmetic shift), as the firmware's is
                const int64_t sum = xn * 2048 + 0x400 + c1 * yn1 + c2 * yn2;
                const int16_t value = Clamp16(sum >= 0 ? sum / 2048 : -((-sum + 2047) / 2048));
                yn2 = yn1;
                yn1 = value;
                out->push_back(value);
            }
        }
    }
    history[0] = int16_t(yn1);
    history[1] = int16_t(yn2);
}

Dsp::Dsp() { Reset(); }

void Dsp::Reset() {
    for (Voice& v : voices_) v = Voice{};
    volume_[0] = volume_[1] = volume_[2] = 0.0f;
    aux_[0] = aux_[1] = false;
    mono_ = false;
    for (QuadFrame& m : mixes_) for (auto& c : m) c.fill(0);
}

void Dsp::ParseConfig(Voice& v, uint8_t* ram, uint32_t base, uint32_t coefficients) {
    const uint32_t flags = R32(ram, base);
    if (!flags) return;
    if (flags & kDirtyReset) v = Voice{};
    if (flags & kDirtyPartialReset) { v.queue.clear(); v.ran_out_at_frame_end = false; }
    if (flags & kDirtyEnable) { v.enabled = R8(ram, base + kEnable) != 0; v.ran_out_at_frame_end = false; }
    if (flags & kDirtySyncCount) v.sync_count = R16(ram, base + kSyncCount);
    if (flags & kDirtyRateMultiplier) {
        const float rate = F32(R32(ram, base + kRateMultiplier));
        v.rate = rate > 0.0f ? rate : 1.0;
    }
    if (flags & kDirtyInterpolation) {
        const uint8_t i = R8(ram, base + kInterpolation);
        // shortcut: the firmware's polyphase filter plays as linear, as Zakuro's does; a filter table if it is heard
        v.interpolation = i == 1 ? Interpolation::Linear : i == 2 ? Interpolation::None : Interpolation::Polyphase;
    }
    if (flags & kDirtyAdpcmCoefficients)
        for (int i = 0; i < 16; ++i) v.coefficients[i] = int16_t(R16(ram, coefficients + uint32_t(i) * 2));
    for (int mix = 0; mix < 3; ++mix) {
        if (!(flags & (kDirtyGain << mix))) continue;
        std::memcpy(v.ramp[mix], v.gain[mix], sizeof v.gain[mix]);
        v.ramping[mix] = true;
        for (int c = 0; c < 4; ++c) v.gain[mix][c] = F32(R32(ram, base + kGain + uint32_t(mix * 4 + c) * 4));
    }
    if (flags & kDirtyFiltersEnabled) {  // a filter switched off forgets its state and coefficients
        const uint16_t on = R16(ram, base + kFiltersEnabled);
        if (!(on & 1)) { v.simple_on = false; ResetSimple(v); } else v.simple_on = true;
        if (!(on & 2)) { v.biquad_on = false; ResetBiquad(v); } else v.biquad_on = true;
    }
    auto half = [&](uint32_t o) { return int32_t(int16_t(R16(ram, base + o))); };
    if (flags & kDirtySimpleFilter) {
        v.simple_on = true;
        v.simple_b0 = half(kSimpleFilter);
        v.simple_a1 = half(kSimpleFilter + 2);
    }
    if (flags & kDirtyBiquadFilter) {
        v.biquad_on = true;
        v.biquad_a[0] = half(kBiquadFilter + 2); v.biquad_a[1] = half(kBiquadFilter);
        v.biquad_b[0] = half(kBiquadFilter + 8); v.biquad_b[1] = half(kBiquadFilter + 6); v.biquad_b[2] = half(kBiquadFilter + 4);
    }
    const uint16_t flags1 = R16(ram, base + kFlags1);  // the embedded buffer brings its format along
    if (flags & (kDirtyFormat | kDirtyEmbeddedBuffer)) {
        const int f = (flags1 >> 2) & 3;
        v.format = f == 0 ? Format::Pcm8 : f == 2 ? Format::Adpcm : Format::Pcm16;
    }
    if (flags & (kDirtyMonoOrStereo | kDirtyEmbeddedBuffer)) v.stereo = (flags1 & 3) == 2;
    const uint32_t play_position = flags & kDirtyPlayPosition ? Dsp32(ram, base + kPlayPosition) : 0;
    if (flags & kDirtyPartialEmbeddedBuffer) {  // the title lengthened the buffer already playing
        const uint32_t played = v.length - v.remaining;
        v.length = std::max(Dsp32(ram, base + kLength), played);
        v.remaining = v.length - played;
        if (v.playing) v.current.length = v.length;
    }
    if (flags & kDirtyEmbeddedBuffer) {
        const uint16_t flags2 = R16(ram, base + kFlags2);
        Buffer b;
        b.address = Dsp32(ram, base + kAddress);
        b.length = Dsp32(ram, base + kLength);
        b.format = v.format;
        b.stereo = v.stereo;
        b.looping = flags2 & 2;
        b.id = R16(ram, base + kBufferId);
        b.has_adpcm = flags2 & 1;
        b.adpcm[0] = int16_t(R16(ram, base + kAdpcmYn));
        b.adpcm[1] = int16_t(R16(ram, base + kAdpcmYn + 2));
        b.play_position = play_position;
        v.queue.push_back(b);
    }
    if (flags & kDirtyBufferQueue) {
        const uint16_t queued = R16(ram, base + kBuffersDirty);
        for (uint32_t slot = 0; slot < 4; ++slot) {
            if (!(queued & (1u << slot))) continue;
            const uint32_t at = base + kBuffers + slot * kBufferSize;
            Buffer b;
            b.length = Dsp32(ram, at + 4);
            if (!b.length) continue;
            b.address = Dsp32(ram, at);
            b.format = v.format;
            b.stereo = v.stereo;
            b.looping = R8(ram, at + 15) != 0;
            b.id = R16(ram, at + 16);
            b.has_adpcm = R8(ram, at + 14) != 0;
            b.adpcm[0] = int16_t(R16(ram, at + 10));
            b.adpcm[1] = int16_t(R16(ram, at + 12));
            b.from_queue = true;
            v.queue.push_back(b);
        }
        W16(ram, base + kBuffersDirty, 0);
    }
    W32(ram, base, 0);  // taken in, as the firmware clears it
}

bool Dsp::Dequeue(Voice& v, const SampleMemory& memory) {
    if (v.queue.empty()) return false;
    size_t index = 0;  // the lowest id waiting, the first of equals
    for (size_t i = 1; i < v.queue.size(); ++i) if (v.queue[i].id < v.queue[index].id) index = i;
    const Buffer b = v.queue[index];
    if (b.looping) v.queue[index].has_played = true;
    else v.queue.erase(v.queue.begin() + std::ptrdiff_t(index));
    const uint32_t start = b.has_played ? 0 : std::min(b.play_position, b.length);  // only the first time through
    v.length = b.length;
    v.remaining = b.length - start;
    v.position = start;
    v.fraction = 0.0;
    v.current_buffer_id = b.id;
    v.last_buffer_id = 0;
    v.buffer_update = b.from_queue && !b.has_played;
    if (b.has_adpcm) { v.history[0] = b.adpcm[0]; v.history[1] = b.adpcm[1]; }
    v.decoded.clear();
    if (b.format == Format::Adpcm) {
        const uint64_t bytes = (uint64_t(b.length) + 13) / 14 * 8;
        const uint8_t* data = bytes <= 0x8000000 ? memory(b.address & ~3u, uint32_t(bytes)) : nullptr;
        if (data) DecodeAdpcm(data, size_t(bytes), b.length, v.coefficients, v.history, &v.decoded);
    }
    v.current = b;
    v.playing = true;
    return true;
}

void Dsp::PlayFrame(Voice& v, const SampleMemory& memory) {
    v.frame = Frame{};
    const bool follows_on = v.ran_out_at_frame_end && !v.queue.empty();
    v.ran_out_at_frame_end = false;
    if (v.remaining == 0 && !follows_on) {
        if (Dequeue(v, memory)) return;
        // out of buffers: the voice switches itself off and reports the buffer it finished as the last one, with
        // none current; a title waits on that to know its sound is over
        v.enabled = false;
        v.buffer_update = true;
        v.last_buffer_id = v.current_buffer_id;
        v.current_buffer_id = 0;
        v.position = 0;
        return;
    }
    v.position = v.length - v.remaining;
    int output = 0;
    while (output < kFrameSamples) {
        if (v.remaining == 0 && !Dequeue(v, memory)) break;
        output = PlayBuffer(v, memory, output);
    }
    // ran out on the frame's last sample: the next buffer follows on from the next frame's first
    v.ran_out_at_frame_end = v.remaining == 0 && output == kFrameSamples;
    for (int s = 0; s < output; ++s) {
        for (int c = 0; c < 2; ++c) {
            int32_t value = v.frame[size_t(s)][size_t(c)];
            if (v.simple_on) {
                value = Clamp16((int64_t(v.simple_b0) * value + int64_t(v.simple_a1) * v.simple_y1[c]) >> 15);
                v.simple_y1[c] = value;
            }
            if (v.biquad_on) {
                const int32_t x0 = value;
                const int64_t sum = int64_t(v.biquad_b[0]) * x0 + int64_t(v.biquad_b[1]) * v.biquad_x[0][c] +
                                    int64_t(v.biquad_b[2]) * v.biquad_x[1][c] + int64_t(v.biquad_a[0]) * v.biquad_y[0][c] +
                                    int64_t(v.biquad_a[1]) * v.biquad_y[1][c];
                value = Clamp16(sum >> 14);
                v.biquad_x[1][c] = v.biquad_x[0][c]; v.biquad_x[0][c] = x0;
                v.biquad_y[1][c] = v.biquad_y[0][c]; v.biquad_y[0][c] = value;
            }
            v.frame[size_t(s)][size_t(c)] = int16_t(value);
        }
    }
}

int Dsp::PlayBuffer(Voice& v, const SampleMemory& memory, int output) {
    const Buffer& b = v.current;
    const uint32_t last = v.playing && b.length ? b.length - 1 : 0;
    const uint32_t size = b.format == Format::Pcm8 ? 1 : 2, channels = b.stereo ? 2 : 1;
    const uint64_t bytes = uint64_t(b.length) * size * channels;
    const uint8_t* data = v.playing && b.format != Format::Adpcm && b.length && bytes <= 0x8000000
                              ? memory(b.address & ~3u, uint32_t(bytes)) : nullptr;
    auto pcm = [&](const uint8_t* p) -> Sample {  // one input sample, both channels
        const uint8_t* q = p + (channels - 1) * size;
        if (size == 1) return {int16_t(int8_t(p[0]) * 256), int16_t(int8_t(q[0]) * 256)};
        return {int16_t(p[0] | p[1] << 8), int16_t(q[0] | q[1] << 8)};
    };
    auto read = [&](uint32_t index) -> Sample {
        if (!v.playing) return {0, 0};
        if (b.format == Format::Adpcm) {
            const int16_t s = index < v.decoded.size() ? v.decoded[index] : 0;
            return {s, s};
        }
        const uint32_t at = index * size * channels;
        if (data) return pcm(data + at);
        const uint8_t* p = memory((b.address & ~3u) + at, size * channels);  // not all of it there: each as it comes
        return p ? pcm(p) : Sample{0, 0};
    };
    for (;;) {
        const uint32_t at = v.length - v.remaining;
        const Sample x0 = read(std::min(at, last));
        v.frame[size_t(output)] = v.interpolation == Interpolation::None || v.fraction == 0.0
                                      ? x0 : Lerp(x0, read(std::min(at + 1, last)), v.fraction);
        ++output;
        // each output sample consumes rate input samples
        const double input = v.fraction + v.rate;
        const uint32_t consumed = input >= double(v.remaining) ? v.remaining : uint32_t(input);
        v.fraction = std::max(input - consumed, 0.0);
        v.remaining -= consumed;
        if (output == kFrameSamples || v.remaining == 0) return output;
    }
}

void Dsp::MixInto(Voice& v, std::array<QuadFrame, 3>& mixes) {
    bool ramping[3];
    std::memcpy(ramping, v.ramping, sizeof ramping);
    v.ramping[0] = v.ramping[1] = v.ramping[2] = false;
    if (!v.enabled) return;
    for (int mix = 0; mix < 3; ++mix) {
        for (int c = 0; c < 4; ++c) {
            auto& out = mixes[size_t(mix)][size_t(c)];
            const float gain = v.gain[mix][c], from = v.ramp[mix][c];
            if (ramping[mix] && from != gain) {  // fading from the old gain to the new over the frame
                const float change = gain - from;
                for (int s = 0; s < kFrameSamples; ++s) {
                    const float g = from + change * (float(s) / float(kFrameSamples - 1));
                    out[size_t(s)] += SatI32(g * float(v.frame[size_t(s)][size_t(c & 1)]));
                }
            } else if (gain != 0.0f) {
                for (int s = 0; s < kFrameSamples; ++s) out[size_t(s)] += SatI32(gain * float(v.frame[size_t(s)][size_t(c & 1)]));
            }
        }
    }
}

void Dsp::ParseMixerConfig(uint8_t* ram, uint32_t base) {
    const uint32_t flags = R32(ram, base);
    if (!flags) return;
    if (flags & kMixMasterVolume) volume_[0] = F32(R32(ram, base + kMixMasterVolumeAt));
    for (uint32_t aux = 0; aux < 2; ++aux) {
        if (flags & (kMixAuxReturnVolume << aux)) volume_[aux + 1] = F32(R32(ram, base + kMixAuxReturnVolumeAt + aux * 4));
        if (flags & (kMixAuxBusEnable << aux)) aux_[aux] = R16(ram, base + kMixAuxBusEnableAt + aux * 2) != 0;
    }
    if (flags & kMixOutputFormat) mono_ = R16(ram, base + kMixOutputFormatAt) == 0;  // surround comes out as stereo
    W32(ram, base, 0);
}

Frame Dsp::Tick(uint8_t* ram, const SampleMemory& memory) {
    const uint32_t read = uint32_t(CurrentRegion(ram)), write = 1 - read;
    const uint32_t configurations = layout::Offset(layout::kSourceConfigurations, read);
    const uint32_t coefficients = layout::Offset(layout::kAdpcmCoefficients, read);
    const uint32_t statuses = layout::Offset(layout::kSourceStatuses, write);
    std::array<QuadFrame, 3> mixes{};
    for (uint32_t i = 0; i < uint32_t(kVoices); ++i) {
        Voice& v = voices_[i];
        ParseConfig(v, ram, configurations + i * kConfigSize, coefficients + i * kCoefficientsSize);
        if (v.enabled) PlayFrame(v, memory);
        MixInto(v, mixes);
        // the status the title's sound library follows its voices by
        const uint32_t s = statuses + i * kStatusSize;
        ram[s] = v.enabled;
        ram[s + 1] = v.buffer_update;
        v.buffer_update = false;
        W16(ram, s + 2, v.sync_count);
        WDsp32(ram, s + 4, v.position);
        W16(ram, s + 8, v.current_buffer_id);
        W16(ram, s + 10, v.last_buffer_id);
    }

    // the final mix: mixes 1 and 2 go out to the title when it asks for them, and what it made of the last ones
    // comes back (its effects: reverb and delay are the title's, not the DSP's)
    ParseMixerConfig(ram, layout::Offset(layout::kDspConfiguration, read));
    const uint32_t from = layout::Offset(layout::kIntermediateMixSamples, read);
    const uint32_t to = layout::Offset(layout::kIntermediateMixSamples, write);
    mixes_[0] = mixes[0];
    for (uint32_t aux = 0; aux < 2; ++aux) {
        const uint32_t off = aux * kAuxMixSize;
        if (!aux_[aux]) { mixes_[aux + 1] = mixes[aux + 1]; continue; }
        for (uint32_t c = 0; c < 4; ++c)
            for (uint32_t s = 0; s < uint32_t(kFrameSamples); ++s) {
                const uint32_t at = (c * kFrameSamples + s) * 4;
                mixes_[aux + 1][c][s] = int32_t(R32(ram, from + off + at));
                W32(ram, to + off + at, uint32_t(mixes[aux + 1][c][s]));
            }
    }
    Frame frame{};
    for (int m = 0; m < 3; ++m) {
        const float volume = volume_[m];
        if (volume == 0.0f) continue;  // a mix at no volume adds nothing
        for (int s = 0; s < kFrameSamples; ++s) {
            float x[4];
            for (int c = 0; c < 4; ++c) x[c] = float(mixes_[size_t(m)][size_t(c)][size_t(s)]) * volume;
            int32_t left, right;
            if (mono_) left = right = std::clamp(SatI32((x[0] + x[1] + x[2] + x[3]) / 2.0f), -32768, 32767);
            else { left = std::clamp(SatI32(x[0] + x[2]), -32768, 32767); right = std::clamp(SatI32(x[1] + x[3]), -32768, 32767); }
            frame[size_t(s)][0] = Clamp16(int64_t(frame[size_t(s)][0]) + left);
            frame[size_t(s)][1] = Clamp16(int64_t(frame[size_t(s)][1]) + right);
        }
    }
    // shortcut: the compressor, DSP status and debug structures are not written; no title read them so far
    const uint32_t out = layout::Offset(layout::kFinalSamples, write);
    for (uint32_t s = 0; s < uint32_t(kFrameSamples); ++s) {
        W16(ram, out + s * 4, uint16_t(frame[s][0]));
        W16(ram, out + s * 4 + 2, uint16_t(frame[s][1]));
    }
    return frame;
}

} // namespace personarm::ctr::audio
