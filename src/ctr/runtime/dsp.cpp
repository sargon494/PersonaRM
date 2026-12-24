// dsp::DSP, the audio DSP's service (docs/CTR_AUDIO.md): the pipes a title drives the firmware through, its
// semaphore and interrupt events, LoadComponent (accepted: the firmware is high level, src/ctr/audio/dsp_hle.h),
// and each audio frame. Commands and replies from 3dbrew.org ("DSP Services"); what each answers follows Zakuro's
// (crates/zakuro-core/src/services/dsp.rs; Copyright (c) fearkov, MIT, see THIRD_PARTY_NOTICES.md).

#include <algorithm>
#include <cstring>

#include "ctr/runtime/runtime.h"

namespace personarm::ctr {

namespace {
constexpr uint32_t kPipeAudio = 2, kPipeBinary = 3;
constexpr size_t kMaxAudio = 2 * 32768;  // a second of output kept for a host that is not taking it
} // namespace

bool Runtime::DspRequest() {
    Thread& t = *Current();
    const uint32_t buf = t.tls + kIpcOffset;
    auto get = [&](uint32_t i) { return mem.Read32(buf + i * 4); };
    auto set = [&](uint32_t i, uint32_t v) { mem.Write32(buf + i * 4, v); };
    const uint32_t cmd = get(0) >> 16;
    auto reply = [&](std::initializer_list<uint32_t> values) {
        set(0, IpcHeader(cmd, uint32_t(values.size()) + 1, 0));
        set(1, 0);
        uint32_t i = 2;
        for (uint32_t v : values) set(i++, v);
    };
    auto signal_semaphore = [&] {
        dsp_value = dsp_mask;  // the firmware reports the mask it was given as satisfied
        if (dsp_semaphore >= 0) SignalEvent(uint32_t(dsp_semaphore));
        for (uint32_t o : dsp_interrupts) SignalEvent(o);
    };
    switch (cmd) {
    case 0x0001: reply({dsp_running ? 0u : 1u}); break;  // RecvData
    case 0x0002: case 0x0004: case 0x000B: reply({1}); break;
    case 0x0003: case 0x0005: case 0x0007: case 0x0009: case 0x000A: case 0x0012: case 0x0013: case 0x0014: case 0x0020:
        if (cmd == 0x0012) dsp_running = false;  // UnloadComponent
        reply({});
        break;
    case 0x0006: case 0x001F: case 0x0021: reply({0}); break;
    case 0x0008: reply({dsp_value}); break;
    case 0x000C: reply({kDspVaddr + (get(1) << 1) + 0x40000}); break;  // ConvertProcessAddressFromDspDram
    case 0x000D: {  // WriteProcessPipe(channel, size, buffer)
        const uint32_t channel = get(1);
        std::vector<uint8_t> d(std::min(get(2), 0x1000u));
        mem.Read(get(4), d.data(), uint32_t(d.size()));
        // shortcut: no AAC decoder (pipe 3); SMT IV does not use it to the title
        if (channel == kPipeBinary && !d.empty()) { Stop("dsp: the AAC decoder is not implemented"); return true; }
        if (channel == kPipeAudio && !d.empty()) {
            if (d[0] == 0) {  // initialize: the firmware answers with where its structures are
                for (auto& p : dsp_pipe) p.clear();
                dsp_pipe[kPipeAudio] = {uint8_t(std::size(audio::layout::kAll)), 0};
                for (uint16_t a : audio::layout::kAll) { dsp_pipe[kPipeAudio].push_back(uint8_t(a)); dsp_pipe[kPipeAudio].push_back(uint8_t(a >> 8)); }
                dsp_hle.Reset();
                dsp_running = true;
            } else if (d[0] == 1) {  // shut down
                for (auto& p : dsp_pipe) p.clear();
                dsp_running = false;
            } else if (d[0] == 2 || d[0] == 3) {  // wake up, sleep
                dsp_running = d[0] == 2;
            }
            signal_semaphore();  // the firmware answers every state change
        }
        reply({});
        break;
    }
    case 0x000E: case 0x0010: {  // ReadPipe / ReadPipeIfPossible(channel, peer, size)
        std::vector<uint8_t>& p = dsp_pipe[get(1) & 7];
        const uint32_t size = get(3) & 0xFFFF, dest = mem.Read32(t.tls + kStaticBuffersOffset + 4);
        const uint32_t n = std::min<uint32_t>(size, uint32_t(p.size()));
        if (n && dest) mem.Write(dest, p.data(), n);
        p.erase(p.begin(), p.begin() + n);
        set(0, IpcHeader(cmd, 2, 2)); set(1, 0); set(2, n); set(3, n << 14 | 2); set(4, dest);  // static buffer 0
        break;
    }
    case 0x000F: reply({uint32_t(dsp_pipe[get(1) & 7].size())}); break;  // GetPipeReadableSize
    case 0x0011:  // LoadComponent: accepted; the firmware is high level
        set(0, IpcHeader(cmd, 2, 2)); set(1, 0); set(2, 1); set(3, 0x100000 << 4 | 0xA); set(4, 0);
        break;
    case 0x0015: {  // RegisterInterruptEvents(interrupt, channel, event): kept whatever the title does with its handle
        const int o = Resolve(get(4));
        if (o >= 0 && !std::count(dsp_interrupts.begin(), dsp_interrupts.end(), uint32_t(o))) {
            objects[o].refs++;
            dsp_interrupts.push_back(uint32_t(o));
        }
        reply({});
        break;
    }
    case 0x0016: {  // GetSemaphoreEventHandle: a handle of the caller's own each time
        if (dsp_semaphore < 0) {
            dsp_semaphore = int(NewObject(Kind::Event, "DSP:semaphore"));
            objects[dsp_semaphore].reset = Reset::OneShot;
            objects[dsp_semaphore].refs++;
        }
        const uint32_t h = NewHandle(uint32_t(dsp_semaphore));
        set(0, IpcHeader(cmd, 1, 2)); set(1, 0); set(2, 0); set(3, h);  // one handle, copied
        break;
    }
    case 0x0017: dsp_mask = get(1); reply({}); break;  // SetSemaphoreMask
    default: return false;
    }
    return true;
}

void Runtime::AudioFrame() {
    if (!dsp_running) return;
    // the firmware plays its voices one frame on, then interrupts the title, whose sound library does one update
    // per interrupt
    auto samples = [this](uint32_t pa, uint32_t size) -> const uint8_t* {
        uint8_t* first = mem.HostOf(pa);
        uint8_t* last = size ? mem.HostOf(pa + size - 1) : first;
        return first && last && last - first == std::ptrdiff_t(size) - 1 ? first : nullptr;
    };
    uint8_t* ram = mem.HostOf(kDspPaddr);
    auto counter = [&](uint32_t region) { const uint8_t* c = ram + audio::layout::Offset(audio::layout::kFrameCounter, region); return c[0] | c[1] << 8; };
    Trace("dsp: tick, frame counters %u / %u, reading region %d", counter(0), counter(1), audio::CurrentRegion(ram));
    bool was[audio::kVoices];
    for (int i = 0; i < audio::kVoices; ++i) was[i] = dsp_hle.voice(i).enabled;
    const audio::Frame frame = dsp_hle.Tick(ram, samples);
    for (int i = 0; i < audio::kVoices; ++i) {
        const audio::Dsp::Voice& v = dsp_hle.voice(i);
        if (v.enabled != was[i])
            Trace("dsp: voice %d %s, %zu queued, rate %g, playing %u", i, v.enabled ? "on" : "off", v.queue.size(), v.rate, v.current_buffer_id);
    }
    for (const auto& s : frame) { audio_out.push_back(s[0]); audio_out.push_back(s[1]); }
    if (audio_out.size() > kMaxAudio) audio_out.erase(audio_out.begin(), audio_out.end() - std::ptrdiff_t(kMaxAudio));
    dsp_value = dsp_mask;
    if (dsp_semaphore >= 0) SignalEvent(uint32_t(dsp_semaphore));
    for (uint32_t o : dsp_interrupts) SignalEvent(o);
}

} // namespace personarm::ctr
