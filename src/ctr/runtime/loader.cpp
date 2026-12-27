// Loading: the library `personarm_ctr prepare` made (recomp.h, the "Library" section of 3dsrecomp's
// docs/interface.md) and the game itself, laid out in memory as the console's loader does (3dbrew.org, "Memory
// layout", "Configuration Memory"; the values follow Zakuro's loader, Copyright (c) fearkov, MIT, see
// THIRD_PARTY_NOTICES.md).

#include <cstring>
#include <ctime>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "ctr/cartridge.h"
#include "ctr/runtime/runtime.h"

namespace personarm::ctr {

namespace {
void* Symbol(void* lib, const char* name) {
#ifdef _WIN32
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(lib), name));
#else
    return dlsym(lib, name);
#endif
}

// The milliseconds since 1900 of local time now, which the console's clock counts.
uint64_t LocalClockMs() {
    const std::time_t now = std::time(nullptr);
    std::tm local{}, utc{};
#ifdef _WIN32
    localtime_s(&local, &now);
    gmtime_s(&utc, &now);
#else
    localtime_r(&now, &local);
    gmtime_r(&now, &utc);
#endif
    const int64_t offset = int64_t(std::difftime(std::mktime(&local), std::mktime(&utc))) + (local.tm_isdst > 0 ? 3600 : 0);
    return uint64_t((int64_t(now) + offset + 2208988800ll) * 1000);
}
} // namespace

bool OpenLibrary(const std::string& path, Library* lib, std::string* err) {
#ifdef _WIN32
    const int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    std::wstring wide(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wide.data(), n);
    void* h = LoadLibraryW(wide.c_str());
#else
    void* h = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
    if (!h) { *err = "cannot load " + path; return false; }
    auto* abi = static_cast<const uint32_t*>(Symbol(h, "recomp_abi"));
    auto* count = static_cast<const uint32_t*>(Symbol(h, "recomp_entry_count"));
    auto* entries = static_cast<const Entry*>(Symbol(h, "recomp_entries"));
    auto* generation = static_cast<const uint32_t*>(Symbol(h, "recomp_generation"));
    if (!abi || !count || !entries) { *err = path + " is not a library prepare made"; return false; }
    if (*abi != kRecompAbi) {
        *err = path + " has interface version " + std::to_string(*abi) + ", this runtime needs " + std::to_string(kRecompAbi) + "; prepare it again";
        return false;
    }
    lib->handle = h;
    lib->abi = *abi;
    lib->generation = generation ? *generation : 0;
    lib->count = *count;
    lib->entries = entries;
    lib->camera_hook = static_cast<void (**)(Context*, uint32_t)>(Symbol(h, "smt4_camera_hook"));
    // shortcut: an older generation (3dsrecomp makes 3 now) runs as it is; prepare again to upgrade (milestone 6)
    return true;
}

bool Runtime::Load(Cartridge* cart, std::string* err) {
    cart_ = cart;
    const ExHeader& x = cart->exheader;
    std::vector<uint8_t> code;
    if (!cart->ReadCode(&code, err)) return false;
    title_id = x.program_id;
    code_hash = 0xCBF29CE484222325ull;
    for (uint8_t b : code) code_hash = (code_hash ^ b) * 0x100000001B3ull;
    camera.available = library.camera_hook && code_hash == kCameraCodeHash;
    if (camera.available)
        *library.camera_hook = [](Context* ctx, uint32_t at) { auto* rt = static_cast<Runtime*>(ctx->user); rt->camera.Step(rt->mem, at); };

    // the config page and the shared page, read-only, in AXI WRAM
    uint8_t* config = mem.HostOf(kAxiPaddr);
    const uint8_t version[3] = {0x00, 0x34, 0x02};  // firmware 11.x's kernel, where every retail console ended
    auto put32 = [](uint8_t* p, uint32_t off, uint32_t v) { std::memcpy(p + off, &v, 4); };
    std::memcpy(config, version, 3);
    put32(config, 0x10, 2);
    config[0x14] = 1;  // production
    config[0x15] = 1;  // retail
    put32(config, 0x18, 0xF297);
    put32(config, 0x30, cart->exheader_raw.size() > 0x20E ? cart->exheader_raw[0x20E] >> 4 & 0xF : 0);  // system mode
    put32(config, 0x40, mem.RegionSize(Region::Application));
    put32(config, 0x44, mem.RegionSize(Region::System));
    put32(config, 0x48, mem.RegionSize(Region::Base));
    std::memcpy(config + 0x60, version, 3);
    put32(config, 0x64, 2);
    put32(config, 0x68, 0xF297);
    uint8_t* shared = mem.HostOf(kAxiPaddr + 0x1000);
    shared[0x04] = 1;  // retail hardware
    shared[0x05] = 1;  // an Old 3DS
    const uint8_t mac[6] = {0x40, 0xF4, 0x07, 0x00, 0x00, 0x01};
    std::memcpy(shared + 0x60, mac, 6);
    shared[0x66] = 3;           // full wifi signal
    shared[0x67] = 2;           // connected
    shared[0x85] = 1 | 5 << 2;  // on the adapter, battery full
    boot_ms_ = clock_ms ? clock_ms : LocalClockMs();
    mem.Map(kConfigVaddr, kAxiPaddr, kPageSize, false);
    mem.Map(kSharedPageVaddr, kAxiPaddr + 0x1000, kPageSize, false);
    mem.Map(kVramVaddr, kVramPaddr, kVramSize, true);
    mem.Map(kDspVaddr, kDspPaddr, kDspSize, true);
    EndFrame();  // writes the clock
    frames = 0;

    // .text, .rodata, .data: laid one after another in .code, each on its own pages
    const CodeSegment* segs[3] = {&x.text, &x.ro, &x.data};
    const bool writable[3] = {false, false, true};
    uint32_t source = 0;
    for (int i = 0; i < 3; ++i) {
        const CodeSegment& s = *segs[i];
        const uint32_t bytes = s.pages * kPageSize;
        uint32_t pa = 0;
        if (bytes && !mem.Allocate(Region::Application, bytes, true, &pa)) { *err = "out of memory for the code"; return false; }
        if (bytes) mem.Map(s.address, pa, bytes, writable[i]);
        if (source + s.size > code.size()) { *err = "the code is shorter than its exheader says"; return false; }
        mem.Write(s.address, code.data() + source, std::min<uint32_t>(bytes, uint32_t(code.size()) - source), true);
        source += bytes;
    }
    // BSS from the end of .data's pages, zeroed; .data's own last page already holds the start of it
    const uint32_t bss_start = x.data.address + x.data.pages * kPageSize, bss_end = x.data.address + x.data.size + x.bss_size;
    if (bss_end > bss_start) {
        const uint32_t size = (bss_end - bss_start + 0xFFF) & ~0xFFFu;
        uint32_t pa = 0;
        if (!mem.Allocate(Region::Application, size, true, &pa)) { *err = "out of memory for BSS"; return false; }
        mem.Map(bss_start, pa, size, true);
    }
    // the main stack under 0x10000000
    const uint32_t stack = (std::max(x.stack_size, 0x4000u) + 0xFFF) & ~0xFFFu;
    uint32_t pa = 0;
    if (!mem.Allocate(Region::Application, stack, true, &pa)) { *err = "out of memory for the stack"; return false; }
    mem.Map(kStackTop - stack, pa, stack, true);

    heap_top = kHeapVaddr;
    linear_base = x.kernel_version >= 0x022C ? kNewLinearVaddr : kLinearVaddr;  // 3dbrew.org, "Memory layout"
    const uint32_t priority = cart->exheader_raw.size() > 0x20F ? cart->exheader_raw[0x20F] : 0x30;
    current = -1;
    CreateThread("main", x.text.address, kStackTop, 0, priority);
    reschedule = true;
    return stop.empty() || (*err = stop, false);
}

} // namespace personarm::ctr
