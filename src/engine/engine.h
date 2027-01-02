#pragma once

#include <array>
#include <cstdint>
#include <fstream>
#include <functional>
#include <string>
#include <memory>
#include <unordered_map>
#include <vector>

#include "cpu/cpu_context.h"
#include "rendering/ps1_gpu.h"
#include "rendering/widescreen_2d.h"
#include "audio/spu_emulator.h"
#include "loader/ps1_bios_hle.h"
#include "loader/disc_reader.h"
#include "loader/exe_loader.h"
#include "core/memory_manager.h"
#include "input/input_manager.h"
#include "input/ps1_pad.h"
#include "trace/trace.h"
#include "hw/cdrom.h"
#include "hw/dma.h"
#include "hw/mdec.h"
#include "audio/xa_adpcm.h"
#include "recomp/runtime/recomp_runtime.h"

namespace personarm {

class MemoryCard;
class StateIO;

/// A declarative RAM patch applied right after the guest (CPU store, DMA word or HLE copy) writes
/// the word at `trigger`. Triggering on a store, not on a PC, is what keeps interpreter and
/// recompiled code identical: generated code only calls back for stores to watched words, at the
/// end of that very instruction, whereas it cannot be stopped at an arbitrary PC in the middle of
/// a compiled function. A file load (overlay DMA / HLE read) therefore triggers it the same way.
/// The patch costs no guest cycles and its own write does not trigger anything.
struct GamePatch {
    struct Bytes { uint32_t address = 0; std::vector<uint8_t> bytes; };
    std::string name;
    uint32_t trigger = 0;            // guest RAM address (any mirror); the whole aligned word triggers
    bool only_if_nonzero = false;    // skip when the trigger word reads zero after the store
    std::vector<Bytes> expect;       // every range must equal RAM when it fires, else the patch is skipped (logged once)
    Bytes write;                     // what to write
};

// ───────────────────────────────────────────────────────────────────────────
// PlayStation 1 Hardware Clock Rates & Timings
// ───────────────────────────────────────────────────────────────────────────

constexpr uint32_t PS1_CPU_CLOCK_HZ    = 33868800; // 33.8688 MHz
constexpr uint32_t PS1_CYCLES_PER_FRAME_NTSC = 564480; // ~60 Hz (33868800 / 60)
// shortcut: 263 NTSC lines spread over the engine's frame budget (hardware: ~2172 cycles/line);
// keeps Timer1 Hblank counts consistent with the end-of-frame VBlank.
constexpr uint32_t kCyclesPerHblank = PS1_CYCLES_PER_FRAME_NTSC / 263;
constexpr size_t   PS1_MAIN_RAM_SIZE   = 2 * 1024 * 1024; // 2 MB Main RAM
constexpr size_t   PS1_SCRATCHPAD_SIZE = 1024; // 1 KB Data Scratchpad (D-Cache)

/// STACK value of a SYSTEM.CNF text (hex), or `fallback` when absent/unparsable.
uint32_t ParseSystemCnfStack(const std::string& cnf, uint32_t fallback);

enum class EngineState {
    Uninitialized,
    Idle,
    Running,
    Paused,
    Stopped
};

struct EngineBootConfig {
    std::string disc_path;
    bool enable_bios_hle = true;
    bool fast_boot = true;
};

// ───────────────────────────────────────────────────────────────────────────
// PersonaRM Engine — Core Central System Coordinator
// ───────────────────────────────────────────────────────────────────────────

class Engine {
public:
    static Engine& Instance();

    bool Initialize(const EngineBootConfig& config = EngineBootConfig{});
    void Shutdown();
    void Reset();

    /// Boot game from optical disc image (.iso / .bin / .cue)
    bool BootFromDisc(const std::string& disc_path);

    /// Boot directly from standalone PS-X executable (useful for unit tests & homebrew)
    bool BootExecutable(const uint8_t* exe_buffer, size_t exe_size);

    /// Executes single hardware frame (~564,480 CPU cycles)
    void RunFrame();

    /// Current execution state
    EngineState GetState() const { return m_state; }
    void SetPaused(bool paused);

    /// Hardware subsystem accessors
    CpuContext& GetCpu() { return m_cpu; }
    const CpuContext& GetCpu() const { return m_cpu; }
    Ps1Gpu& GetGpu() { return m_gpu; }
    /// Widescreen (docs/WIDESCREEN.md): the GTE widens 3D by num/den = 4H/3W and the GPU squeezes 2D drawn
    /// on a 3D scene by the same factor. num == den: off.
    void SetWidescreen(int32_t num, int32_t den);
    /// Null when widescreen is off.
    const Widescreen2D* GetWidescreen2D() const { return m_ws2d.get(); }
    /// Frame interpolation: track GTE projections (the widescreen tracker, else a separate one) and tag 3D
    /// polygons in the GPU command log (Ps1Gpu::SetProjectionTracker). Display-only.
    void TrackProjections(bool on);
    /// PGXP-style precision (docs/PGXP.md): the GTE keeps sub-pixel positions and depths of projected
    /// vertices and the GPU hands them to its draw listener (and the command log). Display-only.
    void SetPrecision(bool on);
    /// Texture filtering (Ps1Gpu::SetTextureFilter, video.texture_filter): 3D polygons told apart by the projection
    /// tracker. Display-only; 0 = off.
    void SetTextureFilter(int mode);
    const Ps1Gpu& GetGpu() const { return m_gpu; }
    SpuEmulator& GetSpu() { return m_spu; }
    const SpuEmulator& GetSpu() const { return m_spu; }
    Ps1BiosHle& GetBios() { return m_bios; }
    hw::CdRom& GetCdRom() { return *m_cdrom; }
    /// Sector source the CD-ROM reads through (mod files, docs/MOD_FILES.md); null = the disc itself
    /// (the default). Kept across Reset; the source stays owned by the caller.
    void SetCdSectorSource(hw::SectorSource* s) { m_cd_override = s; m_cdrom->SetSectorSource(s ? s : &m_cd_source); }
    hw::SectorSource& GetDiscSectorSource() { return m_cd_source; }
    DiscReader& GetDiscReader() { return m_disc_reader; }
    hw::Dma& GetDma() { return *m_dma; }
    hw::Mdec& GetMdec() { return *m_mdec; }

    /// SPU output (voices + CD/XA audio + reverb) produced since the last call: 44.1 kHz stereo,
    /// L,R interleaved, one frame per 768 emulated CPU cycles. Replaces `out`'s contents.
    void TakeAudio(std::vector<int16_t>& out) { m_spu.TakeAudio(out); }

    /// Physical bus access as the CPU sees it (tests, tooling).
    uint32_t Read(uint32_t address, uint32_t size) { return ReadBus(address, size); }
    void Write(uint32_t address, uint32_t value, uint32_t size) { WriteBus(address, value, size); }

    /// Called before every guest instruction (null = off). Return false to stop the run
    /// (state becomes Stopped, RunFrame returns at once). For boot instrumentation, not gameplay.
    using StepHook = std::function<bool(CpuContext&)>;
    void SetStepHook(StepHook hook) { m_step_hook = std::move(hook); }
    /// Called on each SPU key-on write (KON 1F801D88h/8Ah) with the voice mask; and on each GP0 word.
    void SetSpuKeyOnHook(std::function<void(uint32_t)> hook) { m_kon_hook = std::move(hook); }

    trace::ITraceSink* GetTraceSink() const { return m_trace; }

    /// Scripted pad input (boot harness): `mask` (digital pad bits, psx-spx "Controllers": bit 0 Select,
    /// 3 Start, 4-7 Up/Right/Down/Left, 8-11 L2/R2/L1/R1, 12-15 Triangle/Circle/Cross/Square) is held
    /// during frames [frame, frame + frames). Merged with the InputManager state.
    struct PadPress { uint16_t mask = 0; uint64_t frame = 0, frames = 5; };
    void SetPadScript(std::vector<PadPress> script) { m_pad_script = std::move(script); }
    /// "<button>@<frame>[+<frames>]", e.g. "start@300" or "cross@600+10". False on bad syntax.
    static bool ParsePadPress(const std::string& text, PadPress& out);
    /// --input-script: one "<frame> <button> [<hold>]" per line, '#' comments. False (and the 1-based
    /// line in bad_line) on the first bad line.
    static bool ParsePadScript(std::istream& in, std::vector<PadPress>& out, size_t& bad_line);
    /// Live pad state (host input), same bit layout as PadPress::mask; merged with the script and
    /// InputManager on every pad read until changed.
    void SetPadButtons(uint16_t mask) { m_pad_buttons = mask; }
    /// The pad, for the motors the game drives (the host passes them to the player's controller).
    const Ps1Pad& Pad() const { return m_pad; }
    /// Buttons held by the script at the current frame (bit set = pressed).
    uint16_t ScriptedButtons() const;

    /// Memory card in slot 0 (/JOY1, "bu00:") or 1 (/JOY2, "bu10:"); null = no card (the default).
    /// The card stays owned by the caller; the SIO0 port and the HLE BIOS card functions use it, and
    /// RunFrame writes a changed card back to its file at the end of the frame.
    void SetMemoryCard(int slot, MemoryCard* card) { m_cards[slot & 1] = card; m_bios.SetMemoryCard(slot, card); }
    MemoryCard* GetMemoryCard(int slot) const { return m_cards[slot & 1]; }
    /// Write every changed card to its file (atomic). False if a write failed.
    bool FlushMemoryCards();

    const std::vector<uint8_t>& GetRam() const { return m_ram; }
    void SetRam(const std::vector<uint8_t>& ram) { m_ram = ram; OnRamRangeWritten(0, PS1_MAIN_RAM_SIZE); }

    /// Gameplay patches (see GamePatch): replaced as a whole, kept across Reset/boot. Empty (the
    /// default) = nothing is watched and no store path does anything new.
    void SetGamePatches(std::vector<GamePatch> patches);
    /// Applies `g` to RAM right now (live toggles: the trigger may have fired long ago). Same guards as a
    /// store-triggered run (expect bytes, only_if_nonzero) but silent and uncounted; false when it did not apply.
    bool ApplyPatchNow(const GamePatch& g);
    uint64_t PatchesApplied(size_t i) const { return i < m_patch_applied.size() ? m_patch_applied[i] : 0; }
    uint64_t PatchesSkipped(size_t i) const { return i < m_patch_skipped.size() ? m_patch_skipped[i] : 0; }
    /// Serial of the recognized disc ("SLPS-02785"), empty when the boot executable is not a known one.
    const std::string& DiscSerial() const { return m_trace_disc; }
    /// Image identity written into save states: "<serial>#<boot EXE hash>" after BootFromDisc (the hash that
    /// names the native code cache), so two images of one serial (Innocent Sin Rev 1 / translated) keep
    /// their states apart; just the serial after a bare BootExecutable.
    const std::string& StateDiscId() const { return m_state_disc; }
    /// True when a state written for `saved` may load on `running` (both StateDiscId forms): equal, or a
    /// state from before the hash (no '#') whose serial is the running one.
    static bool StateDiscMatches(const std::string& saved, const std::string& running);
    const std::vector<uint8_t>& GetScratchpad() const { return m_scratchpad; }
    void SetScratchpad(const std::vector<uint8_t>& sp) { m_scratchpad = sp; }
    void SetFrameCount(uint64_t count) { m_frame_counter = count; }

    /// Save states (docs/SETTINGS.md "Save states"). Call between frames (never from a hook inside
    /// RunFrame). The state holds the whole machine: CPU/GTE, RAM, scratchpad, GPU, DMA, IRQ,
    /// timers, CD-ROM, MDEC, SPU, SIO0 pad/card protocol, HLE kernel state, lazy device time,
    /// gameplay patch counters and the live recompiled modules. Not in it: memory card images (the
    /// files stay the player's saves), the pad script and host input, trace/debug hooks.
    /// Format: "PRMSTATE", u32 version, disc serial, build id, u64 frame, then tagged sections.
    /// Bump kStateVersion on any change to what SerializeMachine writes: states from other builds load
    /// when the version matches (the build id only logs a warning).
    static constexpr uint32_t kStateVersion = 1;
    void SaveState(std::vector<uint8_t>& out);
    /// False with a reason in *err, machine untouched, when the state is not one of ours, another
    /// format version, another disc, or truncated/corrupt.
    bool LoadState(const std::vector<uint8_t>& in, std::string* err = nullptr);
    /// Build id written into states (git commit at configure time; "dev" without git).
    static const char* BuildId();

    /// Input manager accessor
    InputManager& GetInput() { return m_input; }
    const InputManager& GetInput() const { return m_input; }

    /// Speed & Turbo control (1.0 = normal, 2.0 = 2x, 4.0 = 4x)
    void SetSpeedMultiplier(float mult) { m_speed_multiplier = std::max(0.1f, std::min(mult, 16.0f)); }
    float GetSpeedMultiplier() const { return m_speed_multiplier; }

    /// Framebuffer retrieval for rendering presentation
    void GetCurrentFrame(std::vector<uint32_t>& out_rgba, uint32_t& out_w, uint32_t& out_h);

    uint64_t GetFrameCount() const { return m_frame_counter; }
    /// Emulated time in CPU cycles: instructions plus memory stall cycles.
    uint64_t GetCycles() const { return m_cpu.GetCycleCount() + m_stall_cycles; }

    /// Execution trace (docs/TRACE_FORMAT.md). Null = off. The sink must outlive its use;
    /// Shutdown() emits `end` and detaches it.
    void SetTraceSink(trace::ITraceSink* sink) { m_trace = sink; m_bios.SetTraceSink(sink); }
    /// Write a PRMTRACE file; it is (re)created with its header at the next boot.
    void SetTraceOutput(const std::string& path) { m_trace_path = path; }

    /// Recompiled code (roadmap step 4). Every module is keyed by (base, CodeHash of the words it
    /// translated) and is live while RAM holds exactly those words: checked at boot (the resident
    /// EXE), then lazily for overlays the first time the interpreter loop or a native jump reaches
    /// one of its entries after their code was loaded; any write to a live module's code words (CPU
    /// store, DMA, HLE copy) retires it until it is checked again. When the interpreter loop reaches
    /// a live entry or resume point (call return sites, branch targets) at a clean boundary, the code
    /// runs natively on the CPU state (copied in at entry, out when it hands back); native jumps go
    /// through the same live map, so overlays and the resident code call each other natively. A jump
    /// to an HLE vector runs the same HLE in place; exceptions, IRQ delivery and code nobody compiled
    /// (or whose bytes differ) stay in the interpreter. `quantum` = cycles between service points:
    /// 1 = the interpreter's timing exactly (devices are still advanced lazily, see
    /// SetEagerDevices); larger runs faster but delivers IRQs up to `quantum` cycles late.
    void SetRecompModules(std::vector<const recomp::Module*> modules, uint32_t quantum = 1) {
        m_recomp_modules = std::move(modules);
        m_recomp_quantum = quantum ? quantum : 1;
    }
    struct RecompStats {
        uint64_t entries = 0;              // native runs started from the interpreter loop
        uint64_t native_instructions = 0;  // instructions executed by generated code
        uint64_t interp_resident = 0, interp_overlay = 0, interp_kernel = 0;  // interpreted, by PC region
        uint64_t blocked = 0;              // entry reached with a load in flight or an IRQ due
        uint64_t dispatch_misses = 0;      // native jumps to code nobody compiled (they unwind)
        uint64_t stops = 0;                // service points that handed back (IRQ due, frame end, code retired)
        uint64_t hle_calls = 0;            // HLE vectors run from native code without unwinding
        uint64_t validations = 0;          // modules found in RAM after boot (overlay loads)
        uint64_t hash_mismatches = 0;      // entry word matched but the code hash did not
        uint64_t invalidations = 0;        // live modules retired by a write into their code
        std::unordered_map<uint32_t, uint64_t> exits;  // PC where native runs handed back, stops excluded
        std::unordered_map<std::string, uint64_t> loads;  // validations per module name
        std::vector<uint64_t> interp_by_pc;            // interpreted steps per RAM word (KSEG0)
        uint32_t map_base = 0;                         // address of interp_by_pc[0]
        std::vector<std::string> active, rejected;     // module names live / not in RAM at boot
    };
    const RecompStats& GetRecompStats() const { return m_recomp_stats; }

    /// Devices (timers, SIO0, SPU, CD-ROM, MDEC, DMA) are advanced lazily: only when the CPU touches
    /// MMIO, at the next cycle one of them could raise an IRQ or move data on its own, and at frame
    /// end, always to the end of the last instruction, so every observation matches ticking after
    /// each instruction. true = tick after every instruction (the reference for tests).
    void SetEagerDevices(bool eager) { m_eager_devices = eager; }
    /// Fast loading (setting game.fast_loading, hw::CdRom::SetFastLoading); kept across Reset.
    void SetFastLoading(bool on) { m_fast_loading = on; m_cdrom->SetFastLoading(on); }
    /// Display-only MDEC observer (video.fmv_quality enhanced, hw::Mdec::SetTap); kept across Reset.
    void SetMdecTap(mdec::MacroblockTap* tap) { m_mdec_tap = tap; m_mdec->SetTap(tap); }

private:
    Engine();
    ~Engine();

    void SetupMemoryBus();
    void SerializeMachine(StateIO& io);  // state body, both directions
    void RestoreLiveModules(const std::vector<std::pair<std::string, uint64_t>>& live);

    // Memory read/write dispatchers mapped to MIPS address space
    uint32_t ReadBus(uint32_t address, uint32_t size);
    void WriteBus(uint32_t address, uint32_t value, uint32_t size);
    uint32_t ReadIo(uint32_t physical, uint32_t size);   // everything but RAM and the scratchpad
    void WriteIo(uint32_t physical, uint32_t value, uint32_t size);

    // Interrupt controller (psx-spx "Interrupt Control") and root counters (psx-spx "Timers").
    void RaiseIrq(uint32_t bit) { m_i_stat |= 1u << bit; UpdateIrqLine(); }
    void UpdateIrqLine() {
        m_cpu.SetIrqLine((m_i_stat & m_i_mask) != 0);
        if (m_in_native) {  // generated code holds CAUSE: mirror IP2 and force a service point
            m_native.cause = (m_native.cause & ~0x400u) | (m_cpu.GetRegisters().cp0_cause & 0x400u);
            m_native.deadline = 0;
        }
    }
    void TickTimers(uint32_t cycles);

    struct RootCounter {
        uint32_t value = 0, mode = 0, target = 0;
        uint32_t prescale = 0;  // sysclk/8 remainder (Timer 2)
        bool irq_done = false;  // one-shot mode already fired since the last MODE write
    };
    uint32_t m_i_stat = 0; // 1F801070h
    uint32_t m_i_mask = 0; // 1F801074h
    std::array<RootCounter, 3> m_timers{};
    void TickDevices(uint32_t cycles);
    void WireDevices();

    // DMA view of main RAM (word access, physical address masked to 2 MB).
    struct RamDma : hw::DmaMemory {
        Engine& engine;
        explicit RamDma(Engine& e) : engine(e) {}
        uint32_t ReadWord(uint32_t a) override;
        void WriteWord(uint32_t a, uint32_t v) override;
    };
    uint64_t m_timer_cycles = 0; // GetCycles() value the devices were last advanced to
    // Lazy device time. m_due = end of the last instruction (where ticking after every instruction
    // would have the devices); m_next_event = earliest cycle a device may act on its own.
    uint64_t m_due = 0, m_next_event = 0;
    bool m_eager_devices = false;
    bool m_fast_loading = false;
    mdec::MacroblockTap* m_mdec_tap = nullptr;
    uint64_t NextDeviceEvent() const;  // cycles from m_timer_cycles, >= 1
    void ScheduleDevices();            // recompute m_next_event (and the native deadline)
    uint64_t DueTime() const {
        // Native code: the end of its last instruction is s.cycles, unless nothing ran since
        // m_lag_at (entry, HLE call): then cycles counted outside instructions do not count yet.
        if (!m_in_native) return m_due;
        return m_native.cycles == m_lag_at ? m_due : m_native.cycles;
    }
    void CatchUp() { SyncDevices(DueTime()); }   // before any MMIO access
    uint64_t m_lag_at = ~0ull;
    // CpuContext counts 1 cycle per instruction; main-RAM data loads stall the R3000 (no D-cache).
    // Without this, libetc VSync()'s spin timeout (n<<15 loop passes) expires before the next
    // VBlank and prints "VSync: timeout" during FMVs. Instruction fetches are taken as I-cache hits.
    // unverified: 4 extra cycles per RAM load is an emulator-folklore figure, not measured.
    static constexpr uint32_t kRamLoadStallCycles = 4;
    uint64_t m_stall_cycles = 0;

    EngineState m_state = EngineState::Uninitialized;
    EngineBootConfig m_config;

    // Subsystems
    CpuContext m_cpu;
    Ps1Gpu m_gpu;
    std::unique_ptr<Widescreen2D> m_ws2d;
    std::unique_ptr<Widescreen2D> m_proj;  // TrackProjections without widescreen
    bool m_track_proj = false;
    bool m_pgxp = false;
    int m_filter = 0;
    void WireProjections();
    SpuEmulator m_spu;
    Ps1BiosHle& m_bios;
    DiscReader m_disc_reader;
    InputManager& m_input;
    hw::DiscSectorSource m_cd_source{m_disc_reader};
    hw::SectorSource* m_cd_override = nullptr;
    std::unique_ptr<RamDma> m_dma_mem;
    std::unique_ptr<hw::CdRom> m_cdrom;
    std::unique_ptr<hw::Dma> m_dma;
    std::unique_ptr<hw::Mdec> m_mdec;
    XaAdpcmDecoder m_xa;
    XaResampler m_xa_resampler;
    std::vector<int16_t> m_xa_pcm, m_xa_out;
    void OnXaSector(const uint8_t* raw2352);
    StepHook m_step_hook;

    // Recompiled-code mode (SetRecompModules).
    void RunHle();     // HLE vectors and kernel stubs until guest code is next (or the engine stops)
    bool RunNative();  // false: nothing compiled at PC (or not enterable), the interpreter steps
    void CpuToNative();
    void NativeToCpu();
    static bool NativeExternal(recomp::CpuState& s);
    void ActivateRecomp();
    void SyncDevices(uint64_t now) {
        if (now > m_timer_cycles) {  // never Tick(0): a DRQ-paced DMA would move early
            TickDevices(static_cast<uint32_t>(now - m_timer_cycles));
            m_timer_cycles = now;
        }
        ScheduleDevices();
    }
    static bool NativeService(recomp::CpuState& s);
    static uint32_t NativeRead(void* engine, uint32_t address, uint32_t size);
    static void NativeWrite(void* engine, uint32_t address, uint32_t value, uint32_t size);
    static void NativeCodeWrite(recomp::CpuState& s, uint32_t ram_offset);
    std::vector<const recomp::Module*> m_recomp_modules;
    std::vector<std::pair<uint32_t, uint32_t>> m_recomp_ranges;  // images live at boot, physical [begin, end)
    uint32_t m_recomp_quantum = 1;
    bool m_recomp_on = false;
    bool m_in_native = false;

    // Module registry. Live modules never share a code word; their code words are set in m_watch.
    struct LiveModule {
        const recomp::Module* m = nullptr;
        uint32_t lo = 0, hi = 0;           // RAM offsets of the image, [lo, hi)
        bool live = false;
        uint64_t failed_epoch = ~0ull;     // hash mismatch seen at this m_epoch (no recheck until it moves)
    };
    struct Candidate { uint32_t module, word; };  // a module with an entry here, and its word there
    std::vector<LiveModule> m_mods;
    std::vector<uint32_t> m_cand_at;          // per RAM word: 1 + start in m_cand (0 = none)
    std::vector<Candidate> m_cand;            // runs ended by module == ~0u
    std::vector<uint32_t> m_watch;            // one bit per RAM word: code of live modules
    std::vector<uint32_t> m_hook_bits;        // one bit per RAM word: GamePatch triggers (empty = no patches)
    std::vector<uint32_t> m_wake;             // m_watch | m_hook_bits: what stores check (recomp::CpuState::watch)
    std::vector<GamePatch> m_patches;
    std::vector<uint64_t> m_patch_applied, m_patch_skipped;
    bool m_in_patch = false;
    void RebuildWake();
    void RunPatches(uint32_t ram_offset);
    void WakeWrite(uint32_t ram_offset);
    uint64_t m_epoch = 0;                     // bumped when RAM may hold new code (DMA, HLE copy, retire)
    bool m_code_changed = false;              // a live module was retired: native code must hand back
    bool TryValidate(uint32_t pc);            // a module with an entry at pc is in RAM: make it live
    void SetLive(uint32_t index);
    void Retire(uint32_t index);
    void OnCodeWrite(uint32_t ram_offset) {   // a write landed on a word: patch trigger and/or live code
        if ((m_wake[ram_offset >> 7] >> ((ram_offset >> 2) & 31u)) & 1u) WakeWrite(ram_offset);
    }
    void RetireAt(uint32_t ram_offset);
    void OnRamRangeWritten(uint32_t addr, uint32_t len);  // HLE copies straight into RAM
    void OnRamWord(uint32_t ram_offset) {     // every bus/DMA store to RAM
        if (!m_wake.empty()) OnCodeWrite(ram_offset);
    }

    std::vector<recomp::RecompFn> m_native_map;  // live entries and resume points, by (pc - kNativeLo) / 4
    static constexpr uint32_t kNativeLo = 0x80000000u;  // KSEG0 main RAM, the addresses code is generated for
    recomp::CpuState m_native;
    uint64_t m_frame_target = 0;
    RecompStats m_recomp_stats;
    std::function<void(uint32_t)> m_kon_hook;
    uint32_t m_boot_sp = 0x801FFFF0; // SYSTEM.CNF STACK (BIOS default) when the EXE header has none

    // Physical Memory Buffers
    std::vector<uint8_t> m_ram;        // 2 MB Main RAM
    std::vector<uint8_t> m_scratchpad; // 1 KB D-Cache Scratchpad

    // Quality of Life & Timing
    float m_speed_multiplier = 1.0f;
    // SIO0 (controller / memory card port)
    static constexpr uint32_t kJoyAckCycles = 0x88 * 8 + 0x100;
    uint16_t PadButtons() const;  // scripted + InputManager, bit set = pressed
    void WriteJoyCtrl(uint16_t v);
    void TickJoy(uint32_t cycles);
    uint32_t m_joy_step = 0;  // 0 idle, 1-4 pad read sequence, 5 ignore until deselect, 6 memory card
    std::array<MemoryCard*, 2> m_cards{};
    std::vector<uint8_t> m_joy_rx_fifo;
    uint32_t m_joy_ctrl = 0, m_joy_mode = 0, m_joy_baud = 0;
    bool m_joy_ack_low = false, m_joy_irq = false;
    uint32_t m_joy_ack_timer = 0;  // cycles until /ACK (0 = none pending)
    std::vector<PadPress> m_pad_script;
    Ps1Pad m_pad;
    static constexpr uint32_t kJoyIgnore = 5;  // m_joy_step: ignore until deselect
    uint16_t m_pad_buttons = 0;

    uint64_t m_frame_counter = 0;

    trace::ITraceSink* m_trace = nullptr;
    std::string m_trace_path;  // --trace-out
    std::string m_trace_disc;  // header "disc" (product id when recognized)
    std::string m_state_disc;  // StateDiscId()
    std::unique_ptr<std::ofstream> m_trace_file;
    std::unique_ptr<trace::TraceWriter> m_trace_writer;
};

} // namespace personarm

