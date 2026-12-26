// Tests for src/ctr/audio: ADPCM decoding, the two shared regions and their frame counters, and voices played and
// mixed into the final frame. Synthetic samples only, no game data.
#undef NDEBUG
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "ctr/audio/dsp_hle.h"
#include "ctr/state.h"

using namespace personarm::ctr::audio;

static int g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

static void W16(std::vector<uint8_t>& m, uint32_t o, uint16_t v) { m[o] = uint8_t(v); m[o + 1] = uint8_t(v >> 8); }
static void W32(std::vector<uint8_t>& m, uint32_t o, uint32_t v) { W16(m, o, uint16_t(v)); W16(m, o + 2, uint16_t(v >> 16)); }
static void Dsp32(std::vector<uint8_t>& m, uint32_t o, uint32_t v) { W16(m, o, uint16_t(v >> 16)); W16(m, o + 2, uint16_t(v)); }
static void F32(std::vector<uint8_t>& m, uint32_t o, float f) { uint32_t b; std::memcpy(&b, &f, 4); W32(m, o, b); }
static uint16_t R16(const std::vector<uint8_t>& m, uint32_t o) { return uint16_t(m[o] | m[o + 1] << 8); }

static void TestAdpcm() {
    int16_t coef[16] = {};
    coef[0] = 2048;  // predictor 0: the last sample, times 1.0 (11 fraction bits)
    // a frame at scale 2 (header 0x01) whose nibbles are all 1: each sample is the one before plus 2
    std::vector<uint8_t> data = {0x01, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11};
    int16_t history[2] = {100, 0};
    std::vector<int16_t> out;
    DecodeAdpcm(data.data(), data.size(), 14, coef, history, &out);
    CHECK(out.size() == 14);
    for (int i = 0; i < 14; ++i) CHECK(out[size_t(i)] == 100 + 2 * (i + 1));
    CHECK(history[0] == 128 && history[1] == 126);
    // negative nibbles (0xF = -1), a count that ends inside the frame, and clamping at the top
    data = {0x00, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    int16_t h2[2] = {0, 0};
    coef[0] = 0;
    DecodeAdpcm(data.data(), data.size(), 3, coef, h2, &out);
    CHECK(out.size() == 3 && out[0] == -1 && out[1] == 0 && out[2] == 0);
    CHECK(h2[0] == 0 && h2[1] == 0);
    coef[0] = 2048;
    data = {0x0F, 0x77, 0, 0, 0, 0, 0, 0};  // scale 2^15 times 7: past the top
    int16_t h3[2] = {30000, 0};
    DecodeAdpcm(data.data(), data.size(), 2, coef, h3, &out);
    CHECK(out[0] == 32767 && out[1] == 32767);
}

// DSP RAM with one voice configured, in `region`, to play a mono PCM16 buffer
static const uint32_t kSamples = 0x20000000;
static void Voice(std::vector<uint8_t>& ram, uint32_t region, int voice, uint32_t address, uint32_t length, uint16_t id,
                  float gain, bool looping = false) {
    const uint32_t base = layout::Offset(layout::kSourceConfigurations, region) + uint32_t(voice) * 192;
    W32(ram, base, (1u << 0) | (1u << 1) | (1u << 16) | (1u << 18) | (1u << 19) | (1u << 25));  // format, mono, enable, rate, queue, gain 0
    F32(ram, base + 0x04, gain);  // mix 0, front left
    F32(ram, base + 0x08, gain);  // front right
    F32(ram, base + 0x34, 1.0f);
    W16(ram, base + 0xB4, 1 << 2 | 1);  // PCM16, mono
    ram[base + 0xA0] = 1;
    W16(ram, base + 0x4A, 1);  // queue slot 0
    Dsp32(ram, base + 0x4C, address);
    Dsp32(ram, base + 0x4C + 4, length);
    ram[base + 0x4C + 15] = looping;
    W16(ram, base + 0x4C + 16, id);
}

static void TestRegions() {
    std::vector<uint8_t> ram(0x80000);
    auto counters = [&](uint16_t a, uint16_t b) {
        W16(ram, layout::Offset(layout::kFrameCounter, 0), a);
        W16(ram, layout::Offset(layout::kFrameCounter, 1), b);
        return CurrentRegion(ram.data());
    };
    CHECK(layout::Offset(layout::kFrameCounter, 0) == 0x57FFE && layout::Offset(layout::kFrameCounter, 1) == 0x77FFE);
    CHECK(counters(5, 4) == 0);
    CHECK(counters(4, 5) == 1);
    CHECK(counters(0xFFFF, 0) == 1);       // region 1 wrapped around past region 0
    CHECK(counters(0, 0xFFFF) == 0);
    CHECK(counters(0xFFFF, 0xFFFE) == 0);  // not a wrap: 0xFFFF is the newer

    // the handshake: the title wrote region 1 last; the firmware takes its configuration from there, clears the
    // dirty words, and reports in region 0, which the title reads while it writes the next frame into it
    std::vector<int16_t> pcm(320, 1000);
    auto memory = [&](uint32_t pa, uint32_t size) -> const uint8_t* {
        return pa >= kSamples && pa - kSamples + size <= pcm.size() * 2 ? reinterpret_cast<const uint8_t*>(pcm.data()) + (pa - kSamples) : nullptr;
    };
    counters(7, 8);
    Voice(ram, 1, 3, kSamples, 320, 9, 1.0f);
    Dsp dsp;
    dsp.Tick(ram.data(), memory);
    const uint32_t config = layout::Offset(layout::kSourceConfigurations, 1) + 3 * 192;
    CHECK(R16(ram, config) == 0 && R16(ram, config + 2) == 0 && R16(ram, config + 0x4A) == 0);
    const uint32_t status0 = layout::Offset(layout::kSourceStatuses, 0) + 3 * 12;
    const uint32_t status1 = layout::Offset(layout::kSourceStatuses, 1) + 3 * 12;
    CHECK(ram[status0] == 1 && ram[status0 + 1] == 1);  // enabled; a queued buffer started
    CHECK(R16(ram, status0 + 8) == 9);                  // the buffer playing
    CHECK(ram[status1] == 0);                           // the region the title wrote is left alone
    // the next frame the title writes region 0 with a newer counter: statuses go to region 1
    counters(9, 8);
    dsp.Tick(ram.data(), memory);
    CHECK(ram[status1] == 1 && ram[status1 + 1] == 0 && R16(ram, status1 + 8) == 9);
    CHECK(R16(ram, status1 + 6) == 0);  // the play position at the frame's start, low half: the dequeue frame played nothing
}

static void TestMixing() {
    std::vector<uint8_t> ram(0x80000);
    std::vector<int16_t> pcm(1000);
    for (size_t i = 0; i < 500; ++i) pcm[i] = 1000;
    for (size_t i = 500; i < 1000; ++i) pcm[i] = 2000;
    auto memory = [&](uint32_t pa, uint32_t size) -> const uint8_t* {
        return pa >= kSamples && pa - kSamples + size <= pcm.size() * 2 ? reinterpret_cast<const uint8_t*>(pcm.data()) + (pa - kSamples) : nullptr;
    };
    W16(ram, layout::Offset(layout::kFrameCounter, 0), 1);
    Voice(ram, 0, 0, kSamples, 100, 1, 1.0f);                // 100 samples of 1000 at full gain
    Voice(ram, 0, 5, kSamples + 1000, 300, 2, 0.5f, true);   // 2000 at half gain, looping
    const uint32_t mixer = layout::Offset(layout::kDspConfiguration, 0);
    W32(ram, mixer, 1u << 16 | 1u << 26);
    F32(ram, mixer + 4, 1.0f);
    W16(ram, mixer + 0x16, 1);  // stereo
    Dsp dsp;
    Frame f = dsp.Tick(ram.data(), memory);  // both start their buffers: nothing played yet
    CHECK(f[0][0] == 0 && f[159][1] == 0);
    W16(ram, layout::Offset(layout::kFrameCounter, 0), 2);
    f = dsp.Tick(ram.data(), memory);
    CHECK(f[0][0] == 2000 && f[0][1] == 2000);  // 1000 + 2000 / 2
    CHECK(f[99][0] == 2000 && f[100][0] == 1000 && f[159][1] == 1000);  // voice 0's buffer ends after 100 samples
    const uint32_t out = layout::Offset(layout::kFinalSamples, 1);
    CHECK(int16_t(R16(ram, out)) == 2000 && int16_t(R16(ram, out + 159 * 4 + 2)) == 1000);
    // voice 0 reports its buffer done and switches off; the looping one plays on
    f = dsp.Tick(ram.data(), memory);
    CHECK(!dsp.voice(0).enabled && dsp.voice(0).last_buffer_id == 1 && dsp.voice(0).current_buffer_id == 0);
    CHECK(dsp.voice(5).enabled && dsp.voice(5).current_buffer_id == 2);
    CHECK(f[0][0] == 1000 && f[159][0] == 1000);
    for (int i = 0; i < 10; ++i) f = dsp.Tick(ram.data(), memory);
    CHECK(dsp.voice(5).enabled && f[80][1] == 1000);
    {  // a save state (src/ctr/state.h) in the middle of the looping buffer: the copy plays on the same
        std::vector<uint8_t> state, again;
        personarm::ctr::StateIo w(&state);
        dsp.Serialize(w);
        Dsp copy;
        personarm::ctr::StateIo r(state.data(), state.size());
        copy.Serialize(r);
        CHECK(r.Ok() && r.Left() == 0 && copy.voice(5).position == dsp.voice(5).position && copy.voice(5).queue.size() == dsp.voice(5).queue.size());
        personarm::ctr::StateIo w2(&again);
        copy.Serialize(w2);
        CHECK(again == state);
        std::vector<uint8_t> ram2 = ram;
        for (int i = 0; i < 3; ++i) CHECK(dsp.Tick(ram.data(), memory) == copy.Tick(ram2.data(), memory));
        CHECK(ram == ram2);
    }

    // the master volume and a mono output: (l + r) / 2 of each mix channel pair
    W32(ram, mixer, 1u << 16 | 1u << 26);
    F32(ram, mixer + 4, 0.5f);
    W16(ram, mixer + 0x16, 0);
    f = dsp.Tick(ram.data(), memory);
    CHECK(f[10][0] == 500 && f[10][1] == 500);

    // PCM8 at twice the rate: every other input sample
    std::vector<uint8_t> ram2(0x80000);
    std::vector<int8_t> bytes(400);
    for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = int8_t(i % 2 ? 0 : 10);
    auto memory8 = [&](uint32_t pa, uint32_t size) -> const uint8_t* {
        return pa >= kSamples && pa - kSamples + size <= bytes.size() ? reinterpret_cast<const uint8_t*>(bytes.data()) + (pa - kSamples) : nullptr;
    };
    W16(ram2, layout::Offset(layout::kFrameCounter, 0), 1);
    Voice(ram2, 0, 0, kSamples, 400, 1, 1.0f);
    const uint32_t base = layout::Offset(layout::kSourceConfigurations, 0);
    W16(ram2, base + 0xB4, 0 << 2 | 1);  // PCM8
    F32(ram2, base + 0x34, 2.0f);
    W32(ram2, mixer, 1u << 16);
    F32(ram2, mixer + 4, 1.0f);
    Dsp dsp2;
    dsp2.Tick(ram2.data(), memory8);
    f = dsp2.Tick(ram2.data(), memory8);
    CHECK(f[0][0] == 2560 && f[1][0] == 2560 && f[159][1] == 2560);
}

int main() {
    TestAdpcm();
    TestRegions();
    TestMixing();
    std::printf("unit_test_ctr_audio: %d checks passed\n", g_checks);
    return 0;
}
