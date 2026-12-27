#pragma once

// PersonaRM's own 3DS runtime, milestone 1 of docs/CTR_RUNTIME.md, first part: headless, no GPU or audio. It
// maps the game from the player's image (cartridge.h), loads the library `personarm_ctr prepare` made (recomp.h,
// ABI 4) and runs its threads, answering their svcs with a small kernel (objects, handles, threads switched on
// svcs by priority) and their IPC requests with the services the title screen needs. Anything it does not know
// stops the run with a message naming it. Behaviour follows Zakuro (fearkov, MIT, see THIRD_PARTY_NOTICES.md),
// the runtime the game runs on today, so that its traces can be compared line for line.
//
// Trace lines (--trace), the same text as Zakuro's RUST_LOG=zakuro_core=trace after its "[time LEVEL module] ":
//   [<thread>] svc 0xNN r0=XXXXXXXX r1=... r2=... r3=... @0xPC lr 0xLR
//   IPC <service> cmd 0xNNNN (<n> normal, <m> translate)
//   srv:GetServiceHandle("<name>") -> 0xHANDLE

#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "ctr/audio/dsp_hle.h"
#include "ctr/camera.h"
#include "ctr/gpu/pica.h"
#include "ctr/runtime/abi.h"
#include "ctr/runtime/memory.h"

namespace personarm::ctr {

class Cartridge;
class StateIo;

constexpr uint64_t kCpuHz = 268111856;
constexpr uint64_t kCyclesPerFrame = 4481136;        // the screens refresh at about 59.83 Hz
constexpr uint64_t kCyclesPerAudioFrame = 160 * 8192;
constexpr uint64_t kPreemptInterval = 8192;
constexpr uint64_t kNever = ~0ull;
constexpr uint32_t kThreadExit = 0xFFFFFFF0;          // the lr a new thread gets; returning there ends it
constexpr uint32_t kCurrentThread = 0xFFFF8000, kCurrentProcess = 0xFFFF8001;

constexpr uint64_t NanosToTicks(uint64_t ns) { return ns / 1000000000 * kCpuHz + ns % 1000000000 * kCpuHz / 1000000000; }

/// IPC header word: command id, normal and translate parameter counts (3dbrew.org, "IPC").
constexpr uint32_t IpcHeader(uint32_t command, uint32_t normal, uint32_t translate) {
    return command << 16 | (normal & 0x3F) << 6 | (translate & 0x3F);
}

/// The code a library holds, looked up by address (bit 0 = Thumb).
struct Library {
    void* handle = nullptr;  // the loaded DLL / .so, null for a table given directly (tests)
    uint32_t abi = 0, generation = 0, count = 0;
    const Entry* entries = nullptr;
    void (**camera_hook)(Context*, uint32_t address) = nullptr;  // SMT IV: what kCodePatches' smt4_camera calls
    std::vector<std::pair<uint32_t, Code>> cache = std::vector<std::pair<uint32_t, Code>>(65536, {~0u, nullptr});
    Code Lookup(uint32_t address);
    /// The function whose code holds `address` (the nearest entry at or below it, in the same instruction set):
    /// generated code that stopped for its budget goes on from a block of its function when called with r15 there.
    /// Null when none is near, or the address proved not to be one of its blocks (`no_resume`).
    Code Containing(uint32_t address);
    std::set<uint32_t> no_resume;
};
/// Opens a library prepare made and checks its ABI. False with a message.
bool OpenLibrary(const std::string& path, Library* lib, std::string* err);

/// The console's buttons as hid:USER reports them (3dbrew.org, "HID Shared Memory").
constexpr uint32_t
    kHidA = 1u << 0, kHidB = 1u << 1, kHidSelect = 1u << 2, kHidStart = 1u << 3, kHidRight = 1u << 4,
    kHidLeft = 1u << 5, kHidUp = 1u << 6, kHidDown = 1u << 7, kHidR = 1u << 8, kHidL = 1u << 9, kHidX = 1u << 10,
    kHidY = 1u << 11, kHidCircleRight = 1u << 28, kHidCircleLeft = 1u << 29, kHidCircleUp = 1u << 30,
    kHidCircleDown = 1u << 31;
/// One frame's input: buttons (kHid...), the circle pad (-1..1, up and right positive), the bottom screen's touch.
struct HidInput {
    uint32_t buttons = 0;
    float circle_x = 0, circle_y = 0;
    bool touch = false;
    uint16_t touch_x = 0, touch_y = 0;
    // scripts only, for the free camera (camera.h), not a console input: the right stick, right and up positive; the mouse
    float stick_x = 0, stick_y = 0;
    bool looking = false;
    float mouse_x = 0, mouse_y = 0;
};
/// --input-script: a line "<frame> <A+START...|touch x y|circle x y|stick x y|mouse x y> [<frames held, default 5>]",
/// # comments. stick and mouse (motion each frame) are the free camera's.
struct ScriptedInput { uint64_t frame = 0, frames = 5; HidInput input; };
/// False at the first bad line, numbered in *bad_line.
bool ParseInputScript(const std::string& text, std::vector<ScriptedInput>* out, size_t* bad_line);
/// Every scripted input held at `frame`, merged.
HidInput ScriptedAt(const std::vector<ScriptedInput>& script, uint64_t frame);

/// y2r:u's settings (y2r.cpp): the formats, the size, the coefficients and the buffers of a conversion.
struct Y2r {
    Y2r();
    struct Buffer { uint32_t address = 0; uint16_t transfer = 0, gap = 0; };
    uint32_t input_format = 0, output_format = 0, rotation = 0, line_width = 0, lines = 0, standard = 0, alpha = 0xFF;
    uint32_t dithering[2] = {};
    bool tiled = false, end_interrupt = false;
    int32_t coefficients[8];
    Buffer y, u, v, yuyv, out;
    int event = -1;  // the end event's object, made when the title first asks for it
};
/// The RGB bytes a conversion writes, from its gathered samples: planes of Y, U and V (input formats 0-3), or the
/// YUYV stream in `y` (format 4); output in rows or 8x8 tiles, RGBA8, RGB8, RGB5A1 or RGB565 as the GPU stores them.
std::vector<uint8_t> Y2rConvert(const Y2r& s, const std::vector<uint8_t>& y, const std::vector<uint8_t>& u, const std::vector<uint8_t>& v);

enum class Kind { Thread, Event, Mutex, Semaphore, Arbiter, SharedMemory, Session, Port, Process, ResourceLimit };
enum class Reset { OneShot, Sticky, Pulse };

struct Object {
    Kind kind;
    uint32_t refs = 0;
    std::string name;                // service of a session or port, label of the rest
    uint32_t thread = 0;             // Thread
    Reset reset = Reset::OneShot;    // Event
    bool signaled = false;
    int owner = -1;                  // Mutex: the thread holding it
    uint32_t locks = 0;
    int32_t count = 0, max = 0;      // Semaphore
    std::vector<std::pair<uint32_t, uint32_t>> waiters;  // Arbiter: (thread, address), in arrival order
    uint32_t address = 0, size = 0, paddr = 0;           // SharedMemory: where its owner put it, its pages
    uint32_t sub = 0;                // Session: per-session state (an open file's id)
};

enum class Status { Running, Ready, Sleeping, WaitSync, WaitArbiter, Dead };

struct Thread {
    std::string name;
    Context ctx{};
    uint32_t vfp[32] = {}, fpscr = 0;
    uint32_t priority = 0, tls = 0, guest_id = 0;
    Status status = Status::Ready;
    std::vector<uint32_t> wait_objects;
    bool wait_all = false;
    uint64_t wakeup_at = kNever, running_since = 0;
    bool waited = true;
    uint32_t wait_address = 0;
    bool on_address = false;
    int wait_result = -1;   // -1 none, -2 timed out, else the index of the object that ended the wait
    uint32_t wait_svc = 0;  // the svc that blocked, whose result registers the wake-up writes
    bool Runnable() const { return status == Status::Running || status == Status::Ready; }
    bool Blocked() const { return status == Status::Sleeping || status == Status::WaitSync || status == Status::WaitArbiter; }
};

class Runtime {
public:
    Runtime();
    ~Runtime();

    /// Maps the game's code and the special pages and makes the main thread. False with a message.
    bool Load(Cartridge* cart, std::string* err);
    /// Runs one frame; false once the run stopped (stop says why).
    bool RunFrame();
    void SetTrace(FILE* f) { trace_ = f; }
    /// Save states (src/ctr/state.h): everything above that a frame changes, the services' state, the GPU and the DSP.
    void Serialize(StateIo& io);

    Library library;
    Memory mem;
    std::string stop;  // why the run stopped, empty while it runs
    uint64_t cycles = 0, frames = 0, svcs = 0, requests = 0, swaps = 0;
    uint64_t interpreted = 0;  // instructions run by the interpreter (interpreter.h)
    std::set<uint32_t> missed;  // entry points the library lacks, met at run time (hints, prepare.h), odd for Thumb
    uint64_t cpu_ns = 0, gpu_ns = 0;  // host time spent in the game's code and in the GPU, for the run's summary
    uint64_t clock_ms = 0;     // the console's clock at boot, ms since 1900; 0 takes the local time (set before Load)
    uint64_t title_id = 0, code_hash = 0;  // the game Load loaded and its code (FNV-1a 64), which a save state must match

    FreeCamera camera;  // SMT IV's right stick and mouse: the frontend calls Frame before each RunFrame

    // kernel (kernel.cpp)
    std::vector<Object> objects;
    std::map<uint32_t, uint32_t> handles;  // handle -> object
    uint32_t next_handle = 0x10000;
    std::vector<std::unique_ptr<Thread>> threads;
    int current = -1;
    bool reschedule = false;
    uint32_t heap_top = kHeapVaddr;
    uint32_t linear_base = kLinearVaddr;  // the linear heap's virtual address, from the exheader's kernel version (Load)

    uint32_t NewObject(Kind kind, const std::string& name);
    uint32_t NewHandle(uint32_t object);
    int Resolve(uint32_t handle);  // object id, -1 for none
    void CloseHandle(uint32_t handle);
    void Release(uint32_t object);
    int CreateThread(const std::string& name, uint32_t entry, uint32_t stack, uint32_t arg, uint32_t priority);
    void Svc(uint32_t number);
    void SignalEvent(uint32_t object);
    void SleepCurrent(uint64_t ticks);
    bool Schedule();
    uint64_t NextEvent() const;
    Thread* Current() { return current >= 0 ? threads[current].get() : nullptr; }

    // services (services.cpp)
    void Request(const Object& session);
    void EndFrame();
    void AudioFrame();  // dsp.cpp
    bool DspRequest();  // dsp.cpp; false for a command it does not know
    void HidUpdate();  // hid.cpp
    // GSP and the GPU (gsp.cpp)
    bool GspRequest(uint32_t cmd);  // a gsp::Gpu command, false when it is not implemented
    void GspInterrupt(uint8_t id);
    bool GspOutdrawn();
    void GspRunQueue();
    void GspRefresh();  // the screens take the pictures set for them
    gpu::Pica& Gpu();
    /// What a screen (0 top 400x240, 1 bottom 320x240) shows, upright, 0xAABBGGRR per pixel, row by row.
    std::vector<uint32_t> Screen(int screen);
    /// Where that picture is: its framebuffer's physical address, format and bytes per column. False: none (black).
    bool ScreenBuffer(int screen, uint32_t* address, gpu::Color* format, uint32_t* stride) const;

    /// Stops the run with a message; the first stop wins.
    void Stop(const std::string& why);
    void Trace(const char* fmt, ...);

private:
    void Step(uint64_t deadline);
    void RunCode(uint64_t deadline);
    uint32_t ThreadObject(uint32_t thread);
    void ApplyWaitResult();
    bool IsSignaled(uint32_t object, uint32_t thread) const;
    void Acquire(uint32_t object, uint32_t thread);
    void BeginWait(std::vector<uint32_t> objects, bool all, uint64_t timeout);
    void EndWait(uint32_t thread);
    bool TrySatisfy(uint32_t thread);
    void EndThread(uint32_t thread);
    int PickNext() const;
    void MapTls(Thread& t);
    bool OthersRunnable() const;

    FILE* trace_ = nullptr;
    Cartridge* cart_ = nullptr;
    Host host_{};
    uint64_t next_frame_ = kCyclesPerFrame, next_audio_ = kCyclesPerAudioFrame, next_preempt_ = kPreemptInterval;
    bool relief_ = false;
    uint32_t next_guest_id_ = 0, next_tls_ = 0;
    std::vector<uint32_t> free_tls_;
    std::vector<uint32_t> pulsed_;
    std::map<uint32_t, uint32_t> thread_objects_;  // thread -> its object
    int process_object_ = -1;
    uint64_t boot_ms_ = 0;

public:
    // fs:USER (fs.cpp): read-only files from the image or the runtime, writable archives as host folders under
    // save_dir, laid out as Zakuro lays out its "user" folder (docs/CTR_IO.md)
    bool FsRequest(const std::string& service, uint32_t sub, uint32_t cmd);
    std::string save_dir = "user";  // the frontend sets it before Load
    struct OpenFile {
        std::string path;
        uint64_t image_offset = 0, size = 0;  // a window into the image
        std::shared_ptr<std::vector<uint8_t>> data;  // or bytes of the runtime's (a system archive)
        std::string host;                     // or a file on the host (a writable archive's)
        bool in_image = false;
        uint64_t Size() const;
    };
    struct DirEntry { std::string name; bool directory = false; uint64_t size = 0; };
    struct OpenDir { std::vector<DirEntry> entries; size_t cursor = 0; };
    std::map<uint32_t, OpenFile> files;
    std::map<uint32_t, OpenDir> dirs;
    std::map<uint64_t, std::pair<uint32_t, std::string>> archives;  // handle -> archive id, host folder ("" read-only)
    uint32_t next_file = 1;
    uint64_t next_archive = 1;
    uint64_t fs_busy_until[2] = {};  // the card, the SD card
    uint32_t fs_priority = 0;
    int apt_lock = -1, apt_parameter_event = -1;
    bool apt_parameter = false;
    uint32_t apt_destination = 0;
    bool jump_to_self = false;  // DoApplicationJump to this title: the run starts again from its boot (personarm_ctr)
    int srv_semaphore = -1;
    int gsp_block = -1, gsp_event = -1;
    uint32_t gsp_address = 0, gsp_handle = 0;
    std::pair<uint32_t, uint32_t> gsp_waiting[2] = {};
    bool gsp_waiting_set[2] = {}, gsp_held = false, lcd_black = false;
    std::unique_ptr<gpu::Pica> pica;
    std::vector<uint32_t> lcd = std::vector<uint32_t>(0x1000);  // the registers at 0x1EF00000, the screens' among them
    // hid:USER (hid.cpp): the frontend sets hid_input before each RunFrame
    bool HidRequest(uint32_t cmd);
    HidInput hid_input;
    int hid_block = -1;
    std::vector<uint32_t> hid_events, hid_event_handles;  // objects, and the handles GetIPCHandles gives out
    uint32_t hid_paddr = 0, hid_index = 0, hid_handle = 0, hid_previous = 0;
    uint32_t hid_accelerometer = 0, hid_gyroscope = 0, hid_motion_index[2] = {};  // users, ring positions
    uint64_t hid_ticks[4][2] = {};  // pad, touch, accelerometer, gyroscope: the ring's last two restarts
    // y2r:u (y2r.cpp)
    bool Y2rRequest(uint32_t cmd);
    void Y2rRun();
    Y2r y2r;
    int dsp_semaphore = -1;
    std::vector<uint32_t> dsp_interrupts;
    std::vector<uint8_t> dsp_pipe[8];
    bool dsp_running = false;
    uint32_t dsp_mask = 0, dsp_value = 0;
    audio::Dsp dsp_hle;
    std::vector<int16_t> audio_out;  // what the speakers played since the host took it: stereo at audio::kSampleRate
};

/// A RomFS level 3 image holding `files` (name, bytes) in its root directory, as the system's archives keep
/// theirs (the shared "bad word list" a title reads).
std::vector<uint8_t> BuildRomFs(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files);

} // namespace personarm::ctr
