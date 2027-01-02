// Save states of the Native runtime: src/ctr/state.h, docs/CTR_RUNTIME.md "Save states". The file is a header (the
// format's version, the game's title id and a hash of its code, the body's size and CRC-32) and a body with every
// component's fields in the order of the functions below. The recompiled library is not in it: the code it runs is
// the game's, which the hash pins.

#include "ctr/state.h"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <algorithm>

#include "core/hash.h"
#include "ctr/runtime/runtime.h"

namespace personarm::ctr {

namespace {
constexpr char kMagic[8] = {'P', 'R', 'M', 'C', 'T', 'R', 'S', 'T'};
constexpr uint32_t kStateVersion = 1;
// the sizes of the structs kept as their bytes: one changing makes the states before it unreadable
constexpr uint32_t kLayout = uint32_t((
    ((((sizeof(Context) * 31 + sizeof(Y2r)) * 31 + sizeof(gpu::ShaderUnit)) * 31 + sizeof(gpu::Vertex)) * 31 + sizeof(gpu::LightTables)) * 31 +
    sizeof(audio::Dsp::Buffer)) & 0xFFFFFFFFu);

struct Header {
    char magic[8];
    uint32_t version, layout;
    uint64_t title, code, size;
    uint32_t crc, reserved;
};
static_assert(sizeof(Header) == 48, "no padding");

constexpr std::pair<uint32_t, uint32_t> kMemories[] = {{kFcramPaddr, kFcramSize}, {kVramPaddr, kVramSize}, {kDspPaddr, kDspSize}, {kAxiPaddr, kAxiSize}};

bool ZeroPage(const uint8_t* p) {
    uint64_t any = 0;
    for (uint32_t i = 0; i < kPageSize; i += 8) {
        uint64_t w;
        std::memcpy(&w, p + i, 8);
        any |= w;
    }
    return !any;
}
} // namespace

void Serialize(StateIo& io, Object& o) {
    io.All(o.kind, o.refs, o.name, o.thread, o.reset, o.signaled, o.owner, o.locks, o.count, o.max, o.waiters, o.address, o.size, o.paddr, o.sub);
}
void Serialize(StateIo& io, Thread& t) {
    Context c = t.ctx;  // without the host's pointers, which Runtime::Serialize sets again: the same state, the same bytes
    c.read_pages = c.write_pages = nullptr;
    c.vfp = c.fpscr = nullptr;
    c.host = nullptr;
    c.user = nullptr;
    io(c);
    if (io.Loading()) t.ctx = c;
    io.All(t.name, t.vfp, t.fpscr, t.priority, t.tls, t.guest_id, t.status, t.wait_objects, t.wait_all, t.wakeup_at, t.running_since,
           t.waited, t.wait_address, t.on_address, t.wait_result, t.wait_svc);
}
void Serialize(StateIo& io, Runtime::OpenFile& f) {
    io.All(f.path, f.image_offset, f.size, f.data);
    io.Path(f.host);
    io(f.in_image);
}
void Serialize(StateIo& io, Runtime::DirEntry& e) { io.All(e.name, e.directory, e.size); }
void Serialize(StateIo& io, Runtime::OpenDir& d) { io.All(d.entries, d.cursor); }

namespace audio {
void Serialize(StateIo& io, Dsp::Voice& v) {
    io.All(v.enabled, v.stereo, v.playing, v.buffer_update, v.ran_out_at_frame_end, v.sync_count, v.current_buffer_id, v.last_buffer_id,
           v.rate, v.fraction, v.format, v.interpolation, v.simple_on, v.biquad_on, v.simple_b0, v.simple_a1, v.simple_y1, v.biquad_b,
           v.biquad_a, v.biquad_x, v.biquad_y, v.gain, v.ramp, v.ramping, v.coefficients, v.history, v.queue, v.current, v.decoded,
           v.remaining, v.length, v.position, v.frame);
}
void Dsp::Serialize(StateIo& io) { io.All(voices_, volume_, aux_, mono_, mixes_); }
} // namespace audio

void gpu::Pica::Serialize(StateIo& io) {
    const uint64_t version = light_tables_.version;
    io.All(regs, vs, stats, light_tables_.entries, fog_table_, fixed_, fixed_words_, fixed_count_, immediate_count_, immediate_, strip_, strip_count_,
           strip_slot_, list_count_, list_, jump_addr_, jump_size_, jump_, skipping_, skipped_, refused_);
    if (io.Loading()) {
        light_tables_.version = version + 1;  // new to a host GPU's copy of the tables
        decoded_.clear();
        state_dirty = true;
    }
}

void Memory::Serialize(StateIo& io) {
    // each memory as the pages that are not all zeros
    for (std::vector<uint8_t>* m : {&fcram_, &vram_, &dsp_, &axi_}) {
        const uint32_t count = uint32_t(m->size() / kPageSize);
        std::vector<uint32_t> pages;
        if (!io.Loading())
            for (uint32_t p = 0; p < count; ++p)
                if (!ZeroPage(m->data() + size_t(p) * kPageSize)) pages.push_back(p);
        io(pages);
        if (io.Loading()) std::fill(m->begin(), m->end(), uint8_t(0));
        for (uint32_t p : pages) {
            if (p >= count) { io.Fail(); return; }
            io.Bytes(m->data() + size_t(p) * kPageSize, kPageSize);
        }
    }
    io.Bytes(used_.data(), used_.size());
    // the page tables: (virtual page, physical address | 1 when writable)
    std::vector<std::array<uint32_t, 2>> maps;
    if (!io.Loading())
        for (uint32_t v = 0; v < phys_.size(); ++v)
            if (phys_[v]) maps.push_back({v, phys_[v] | (write_[v] ? 1u : 0u)});
    io(maps);
    if (!io.Loading()) return;
    std::fill(read_.begin(), read_.end(), nullptr);
    std::fill(write_.begin(), write_.end(), nullptr);
    std::fill(phys_.begin(), phys_.end(), 0u);
    for (const auto& [v, pa] : maps)
        if (v < phys_.size()) Map(v << 12, pa & ~1u, kPageSize, pa & 1);
}

void Runtime::Serialize(StateIo& io) {
    io.root = save_dir;
    mem.Serialize(io);
    io.All(cycles, frames, svcs, requests, swaps, interpreted);
    // the kernel
    io.All(objects, handles, next_handle, threads, current, reschedule, heap_top);
    io.All(next_frame_, next_audio_, next_preempt_, relief_, next_guest_id_, next_tls_, free_tls_, pulsed_, thread_objects_, process_object_, boot_ms_);
    // fs:USER, its writable archives' folders relative to save_dir as the open files' are
    io.All(files, dirs);
    uint64_t n = archives.size();
    io(n);
    if (io.Loading()) archives.clear();
    auto it = archives.begin();
    for (uint64_t i = 0; i < n && io.Ok(); ++i) {
        uint64_t handle = io.Loading() ? 0 : it++->first;
        io(handle);
        auto& [id, folder] = archives[handle];
        io(id);
        io.Path(folder);
    }
    io.All(next_file, next_archive, fs_busy_until, fs_priority);
    // APT, srv:, gsp::Gpu and the GPU, hid:USER, y2r:u, dsp::DSP
    io.All(apt_lock, apt_parameter_event, apt_parameter, apt_destination, srv_semaphore);
    io.All(gsp_block, gsp_event, gsp_address, gsp_handle, gsp_waiting, gsp_waiting_set, gsp_held, lcd_black, lcd);
    Gpu().Serialize(io);
    io.All(hid_block, hid_events, hid_event_handles, hid_paddr, hid_index, hid_handle, hid_previous, hid_accelerometer, hid_gyroscope,
           hid_motion_index, hid_ticks);
    io(y2r);
    io.All(dsp_semaphore, dsp_interrupts, dsp_pipe, dsp_running, dsp_mask, dsp_value, audio_out);
    dsp_hle.Serialize(io);
    if (!io.Loading()) return;
    for (auto& t : threads) {  // the host's pointers, which the bytes of a context do not carry over
        Context& c = t->ctx;
        c.read_pages = mem.read_pages();
        c.write_pages = mem.write_pages();
        c.vfp = t->vfp;
        c.fpscr = &t->fpscr;
        c.host = &host_;
        c.user = this;
    }
}

std::vector<uint8_t> SaveState(Runtime& rt) {
    std::vector<uint8_t> out;
    CaptureState(rt, out);
    SealState(out);
    return out;
}

void SealState(std::vector<uint8_t>& out) {
    const uint32_t crc = Crc32(out.data() + sizeof(Header), out.size() - sizeof(Header));
    std::memcpy(out.data() + offsetof(Header, crc), &crc, sizeof crc);
}

void CaptureState(Runtime& rt, std::vector<uint8_t>& out) {
    if (rt.pica)  // what the host GPU drew and memory does not have yet
        for (auto [base, size] : kMemories) rt.pica->SyncMemory(base, size);
    out.assign(sizeof(Header), 0);
    StateIo io(&out);
    rt.Serialize(io);
    Header h{};
    std::memcpy(h.magic, kMagic, 8);
    h.version = kStateVersion;
    h.layout = kLayout;
    h.title = rt.title_id;
    h.code = rt.code_hash;
    h.size = out.size() - sizeof h;
    std::memcpy(out.data(), &h, sizeof h);
}

bool LoadState(Runtime& rt, const std::vector<uint8_t>& state, std::string* err) {
    Header h{};
    if (state.size() < sizeof h || std::memcmp(state.data(), kMagic, 8)) return *err = "not a save state of the Native engine", false;
    std::memcpy(&h, state.data(), sizeof h);
    if (h.version != kStateVersion || h.layout != kLayout)
        return *err = "made by another version of PersonaRM (state format " + std::to_string(h.version) + ", this one reads " +
                      std::to_string(kStateVersion) + ")", false;
    if (h.title != rt.title_id) {
        char b[80];
        std::snprintf(b, sizeof b, "of another game (title %016llX)", static_cast<unsigned long long>(h.title));
        return *err = b, false;
    }
    if (h.code != rt.code_hash) return *err = "of another version of this game", false;
    if (h.size != state.size() - sizeof h || Crc32(state.data() + sizeof h, size_t(h.size)) != h.crc) return *err = "damaged", false;
    StateIo io(state.data() + sizeof h, size_t(h.size));
    rt.Serialize(io);
    if (!io.Ok() || io.Left()) {  // a state this build cannot read whole: what it holds is half replaced
        rt.Stop("a save state could not be loaded whole");
        return *err = "could not be read whole", false;
    }
    // the title has its save data open: with that folder gone its saves would fail, and SMT IV says "Save complete"
    std::error_code ec;
    for (const auto& [handle, archive] : rt.archives)
        if (archive.first == 4 /* save data */) std::filesystem::create_directories(std::filesystem::u8path(archive.second), ec);
    rt.camera.Reset();
    if (rt.pica)  // a host GPU's copies of memory are all out of date
        for (auto [base, size] : kMemories) rt.pica->Wrote(base, size);
    return true;
}

bool SaveStateFile(Runtime& rt, const std::string& path, std::string* err) {
    return WriteStateFile(SaveState(rt), path, err);
}

bool WriteStateFile(const std::vector<uint8_t>& state, const std::string& path, std::string* err) {
    namespace fs = std::filesystem;
    const fs::path p = fs::u8path(path);
    fs::path tmp = p;
    tmp += ".tmp";
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    bool ok;
    {
        std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(state.data()), std::streamsize(state.size()));
        ok = bool(o);
    }
    if (ok) fs::rename(tmp, p, ec);  // whole or not at all: a crash never leaves half a state
    if (ok && !ec) return true;
    fs::remove(tmp, ec);
    return *err = "cannot write " + path, false;
}

bool LoadStateFile(Runtime& rt, const std::string& path, std::string* err) {
    std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
    if (!in) return *err = "cannot read " + path, false;
    in.seekg(0, std::ios::end);
    std::vector<uint8_t> state(size_t(std::max<std::streamoff>(in.tellg(), 0)));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(state.data()), std::streamsize(state.size()));
    if (!in) return *err = "cannot read " + path, false;
    return LoadState(rt, state, err);
}

} // namespace personarm::ctr
