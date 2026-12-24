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
#include <string>
#include <vector>

#include "ctr/gpu/pica.h"
#include "ctr/runtime/abi.h"
#include "ctr/runtime/memory.h"

namespace personarm::ctr {

class Cartridge;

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
    std::vector<std::pair<uint32_t, Code>> cache = std::vector<std::pair<uint32_t, Code>>(65536, {~0u, nullptr});
    Code Lookup(uint32_t address);
};
/// Opens a library prepare made and checks its ABI. False with a message.
bool OpenLibrary(const std::string& path, Library* lib, std::string* err);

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

    Library library;
    Memory mem;
    std::string stop;  // why the run stopped, empty while it runs
    uint64_t cycles = 0, frames = 0, svcs = 0, requests = 0, swaps = 0;

    // kernel (kernel.cpp)
    std::vector<Object> objects;
    std::map<uint32_t, uint32_t> handles;  // handle -> object
    uint32_t next_handle = 0x10000;
    std::vector<std::unique_ptr<Thread>> threads;
    int current = -1;
    bool reschedule = false;
    uint32_t heap_top = kHeapVaddr;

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
    void AudioFrame();
    void HidUpdate();
    // GSP and the GPU (gsp.cpp)
    bool GspRequest(uint32_t cmd);  // a gsp::Gpu command, false when it is not implemented
    void GspInterrupt(uint8_t id);
    bool GspOutdrawn();
    void GspRunQueue();
    void GspRefresh();  // the screens take the pictures set for them
    gpu::Pica& Gpu();
    /// What a screen (0 top 400x240, 1 bottom 320x240) shows, upright, 0xAABBGGRR per pixel, row by row.
    std::vector<uint32_t> Screen(int screen);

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
    // service state (services.cpp)
    struct OpenFile {
        std::string path;
        uint64_t image_offset = 0, size = 0;  // a window into the image
        std::shared_ptr<std::vector<uint8_t>> data;  // or bytes of the runtime's (a system archive, the play coins)
        bool in_image = false;
        uint64_t Size() const { return in_image ? size : data->size(); }
    };
    std::shared_ptr<std::vector<uint8_t>> play_coins;
    std::map<uint32_t, OpenFile> files;
    std::map<uint64_t, uint32_t> archives;  // handle -> archive id
    uint32_t next_file = 1;
    uint64_t next_archive = 1;
    uint64_t fs_busy_until[2] = {};  // the card, the SD card
    uint32_t fs_priority = 0;
    int apt_lock = -1, apt_parameter_event = -1;
    bool apt_parameter = false;
    uint32_t apt_destination = 0;
    int srv_semaphore = -1;
    int gsp_block = -1, gsp_event = -1;
    uint32_t gsp_address = 0, gsp_handle = 0;
    std::pair<uint32_t, uint32_t> gsp_waiting[2] = {};
    bool gsp_waiting_set[2] = {}, gsp_held = false, lcd_black = false;
    std::unique_ptr<gpu::Pica> pica;
    std::vector<uint32_t> lcd = std::vector<uint32_t>(0x1000);  // the registers at 0x1EF00000, the screens' among them
    int hid_block = -1;
    std::vector<uint32_t> hid_events, hid_event_handles;  // objects, and the handles GetIPCHandles gives out
    uint32_t hid_paddr = 0, hid_index = 0, hid_accelerometer = 0, hid_handle = 0;
    uint64_t hid_pad_ticks[2] = {}, hid_touch_ticks[2] = {};
    uint32_t hid_buttons = 0, hid_last = 0;  // held now (3dbrew.org, "HID Shared Memory": A bit 0, B 1, ...), at the last update
    int dsp_semaphore = -1;
    std::vector<uint32_t> dsp_interrupts;
    std::vector<uint8_t> dsp_pipe[8];
    bool dsp_running = false;
    uint32_t dsp_mask = 0, dsp_value = 0;
};

/// A RomFS level 3 image holding `files` (name, bytes) in a nameless directory under the root, as the system's
/// archives keep theirs (the shared "bad word list" a title reads).
std::vector<uint8_t> BuildRomFs(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files);

} // namespace personarm::ctr
