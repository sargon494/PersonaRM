#include "core/sampling_profiler.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <unordered_map>

namespace personarm::prof {
namespace {

constexpr uint32_t kDepth = 64;
struct Sample { uint64_t frame, us; uint32_t n; uint64_t pc[kDepth]; };
struct HostFn { uint64_t ptr; const recomp::Module* mod; uint32_t guest; bool resume; };

HANDLE g_thread = nullptr;
std::thread g_sampler;
std::atomic<bool> g_run{false};
std::vector<Sample> g_samples;
std::string g_path;
std::function<uint64_t()> g_frame;
std::vector<HostFn> g_fns;                 // f_ and r_ of every module, by host address
uint64_t g_dll_lo = 0, g_dll_hi = 0;       // the generated code's DLL
ULONG_PTR g_stack_lo = 0, g_stack_hi = 0;  // the emulation thread's stack

bool OnStack(uint64_t a) { return a >= g_stack_lo && a + 16 <= g_stack_hi; }

// Walks the suspended thread's stack from `c` into s.pc. SEH-guarded: a frame caught mid-prologue can
// hand the unwinder a bad stack pointer; the sample then just ends there.
void Walk(CONTEXT& c, Sample& s) {
    __try {
        while (s.n < kDepth && c.Rip && OnStack(c.Rsp)) {
            s.pc[s.n++] = c.Rip;
            DWORD64 base = 0;
            if (PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(c.Rip, &base, nullptr)) {
                void* handler = nullptr;
                DWORD64 establisher = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, f, &c, &handler, &establisher, nullptr);
            } else if (c.Rip >= g_dll_lo && c.Rip < g_dll_hi && OnStack(c.Rbp)) {  // TinyCC frame without unwind data: rbp chain
                c.Rsp = c.Rbp + 16;
                c.Rip = *reinterpret_cast<DWORD64*>(c.Rbp + 8);
                c.Rbp = *reinterpret_cast<DWORD64*>(c.Rbp);
            } else {  // leaf
                c.Rip = *reinterpret_cast<DWORD64*>(c.Rsp);
                c.Rsp += 8;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void Loop() {
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    LARGE_INTEGER freq, t0, t;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    Sample s;
    while (g_run) {
        LARGE_INTEGER due;
        due.QuadPart = -2500;  // 250 us, relative
        SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
        WaitForSingleObject(timer, INFINITE);
        if (SuspendThread(g_thread) == DWORD(-1)) break;
        CONTEXT c{};
        c.ContextFlags = CONTEXT_FULL;
        s.n = 0;
        // Nothing here may allocate or take a lock the suspended thread could hold.
        if (GetThreadContext(g_thread, &c)) Walk(c, s);
        ResumeThread(g_thread);
        QueryPerformanceCounter(&t);
        s.us = uint64_t((t.QuadPart - t0.QuadPart) * 1000000 / freq.QuadPart);
        s.frame = g_frame();
        g_samples.push_back(s);
    }
    CloseHandle(timer);
}

std::string ModuleName(uint64_t pc) {
    HMODULE h = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(pc), &h))
        GetModuleBaseNameA(GetCurrentProcess(), h, name, sizeof name);
    return name;
}

// Generated code: f_X is the body of X, or (X with resume points) a wrapper placed right after the body
// b_X, followed by the wrapper r_X. 'w' marks a wrapper: the frame inside it is X.
std::string GuestLabel(uint64_t pc) {
    DWORD64 base = 0;
    if (PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(pc, &base, nullptr)) {  // exact: the host function's start
        const uint64_t start = base + rf->BeginAddress;
        auto it = std::lower_bound(g_fns.begin(), g_fns.end(), start, [](const HostFn& f, uint64_t v) { return f.ptr < v; });
        if (it == g_fns.end()) return "x generated";
        char kind = 'g';
        const HostFn* own = &*it;
        if (it->ptr == start) {
            if (it->resume) kind = 'w', own = it != g_fns.begin() ? &*(it - 1) : own;  // r_X
            else if (it + 1 != g_fns.end() && (it + 1)->resume) kind = 'w';         // f_X wrapper of b_X
        }  // else: b_X, the body right before f_X (= *it)
        char buf[96];
        std::snprintf(buf, sizeof buf, "%c %s %08X", kind, own->mod->name, own->guest);
        return buf;
    }
    auto it = std::upper_bound(g_fns.begin(), g_fns.end(), pc, [](uint64_t v, const HostFn& f) { return v < f.ptr; });
    if (it == g_fns.begin()) return "x generated";
    const HostFn& p = *(it - 1);
    const HostFn* own = &p;
    char kind = 'g';
    if (p.resume) {
        if (pc - p.ptr < 64 && it - g_fns.begin() >= 2) kind = 'w', own = &*(it - 2);
        else {  // past r_X: the body b_Y of the next function
            while (it != g_fns.end() && it->resume) ++it;
            if (it == g_fns.end()) return "x generated";
            own = &*it;
        }
    } else if (it != g_fns.end() && it->resume) {
        kind = 'w';
    }
    char buf[96];
    std::snprintf(buf, sizeof buf, "%c %s %08X", kind, own->mod->name, own->guest);
    return buf;
}

}  // namespace

void StartFromEnv(const std::vector<const recomp::Module*>& modules, std::function<uint64_t()> frame) {
    const char* path = std::getenv("PRM_PROFILE");
    if (!path || !*path || g_run) return;
    g_path = path;
    g_frame = std::move(frame);
    for (const recomp::Module* m : modules) {
        for (size_t i = 0; i < m->count; ++i) g_fns.push_back({uint64_t(m->entries[i].fn), m, m->entries[i].address, false});
        for (size_t i = 0; i < m->resume_count; ++i) g_fns.push_back({uint64_t(m->resume[i].fn), m, 0, true});
    }
    std::sort(g_fns.begin(), g_fns.end(), [](const HostFn& a, const HostFn& b) { return a.ptr < b.ptr; });
    g_fns.erase(std::unique(g_fns.begin(), g_fns.end(), [](const HostFn& a, const HostFn& b) { return a.ptr == b.ptr; }),
                g_fns.end());
    if (!g_fns.empty()) {
        HMODULE h = nullptr;
        MODULEINFO mi{};
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(g_fns[0].ptr), &h) &&
            GetModuleInformation(GetCurrentProcess(), h, &mi, sizeof mi))
            g_dll_lo = uint64_t(mi.lpBaseOfDll), g_dll_hi = g_dll_lo + mi.SizeOfImage;
    }
    GetCurrentThreadStackLimits(&g_stack_lo, &g_stack_hi);
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_thread,
                    THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0);
    g_samples.reserve(1 << 18);
    g_run = true;
    g_sampler = std::thread(Loop);
    std::fprintf(stderr, "[profile] sampling to %s (%zu generated functions)\n", path, g_fns.size());
}

void Stop() {
    if (!g_run) return;
    g_run = false;
    g_sampler.join();
    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(proc, nullptr, TRUE);
    std::unordered_map<uint64_t, std::string> labels;
    auto label = [&](uint64_t pc) -> const std::string& {
        auto it = labels.find(pc);
        if (it != labels.end()) return it->second;
        std::string l;
        if (pc >= g_dll_lo && pc < g_dll_hi) {
            l = GuestLabel(pc);
        } else {
            alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 256];
            auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
            sym->SizeOfStruct = sizeof(SYMBOL_INFO);
            sym->MaxNameLen = 255;
            DWORD64 disp = 0;
            const std::string mod = ModuleName(pc);
            const bool ours = mod.rfind("personarm", 0) == 0;
            l = ours && SymFromAddr(proc, pc, &disp, sym) ? "h " + std::string(sym->Name) : "x " + mod;
        }
        for (char& ch : l) if (ch == '\t' || ch == '\n') ch = ' ';
        return labels.emplace(pc, std::move(l)).first->second;
    };
    FILE* f = std::fopen(g_path.c_str(), "wb");
    if (!f) { std::fprintf(stderr, "[profile] cannot write %s\n", g_path.c_str()); return; }
    std::fprintf(f, "# PRM_PROFILE v1 samples=%zu\n# frame\tus\tstack (innermost first)\n", g_samples.size());
    std::vector<std::string> st;
    for (const Sample& s : g_samples) {
        st.clear();
        for (uint32_t i = 0; i < s.n; ++i) st.push_back(label(s.pc[i]));
        for (size_t i = 0; i + 1 < st.size(); ++i)  // the frame inside a wrapper of X is X
            if (st[i + 1][0] == 'w') st[i] = "g" + st[i + 1].substr(1);
        std::fprintf(f, "%llu\t%llu", (unsigned long long)s.frame, (unsigned long long)s.us);
        for (const std::string& l : st)
            if (l[0] != 'w') std::fprintf(f, "\t%s", l.c_str());
        std::fprintf(f, "\n");
    }
    std::fclose(f);
    SymCleanup(proc);
    std::fprintf(stderr, "[profile] %zu samples written to %s\n", g_samples.size(), g_path.c_str());
}

}  // namespace personarm::prof

#else

namespace personarm::prof {
void StartFromEnv(const std::vector<const recomp::Module*>&, std::function<uint64_t()>) {}
void Stop() {}
}  // namespace personarm::prof

#endif
