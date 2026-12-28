// The kernel of docs/CTR_RUNTIME.md's runtime: objects and handles, threads and their scheduling, the svcs, and
// the run loop that calls the recompiled code. Adapted from Zakuro's kernel (crates/zakuro-core/src/kernel and
// lib.rs; Copyright (c) fearkov, MIT, see THIRD_PARTY_NOTICES.md), which SMT IV runs on today: the same
// priorities, wake-ups and costs, so that the two runs make the same calls in the same order.
// svc numbers and arguments: 3dbrew.org, "SVC".

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "ctr/runtime/interpreter.h"
#include "ctr/runtime/runtime.h"

namespace personarm::ctr {

namespace {
constexpr uint32_t kResultTimeout = 0x09401BFE, kInvalidHandle = 0xD8E007F7, kOutOfMemory = 0xD86007F3;
constexpr uint32_t kMisalignedSize = 0xE0E01BF2, kInvalidAddress = 0xE0E01BF5, kInvalidEnum = 0xE0E01BED;
constexpr uint64_t kStarvation = 4 * kCyclesPerFrame;  // a thread running this long without waiting shares the core
constexpr uint64_t kYieldTicks = 20000;                // a zero sleep while others are ready steps aside this long
constexpr uint64_t kSystemTickCost = 150;              // two GetSystemTick in a row on the console
const uint64_t kRequestTicks = NanosToTicks(39000);    // a service request keeps its thread waiting this long

Runtime* Of(Context* ctx) { return static_cast<Runtime*>(ctx->user); }

// Accesses the page tables send here: an unmapped or read-only page (I/O is not mapped for an application).
void Fault(Context* ctx, uint32_t address, bool write) {
    char b[96];
    std::snprintf(b, sizeof b, "%s unmapped or read-only 0x%08X (lr 0x%08X)", write ? "write to" : "read of", address, ctx->r[14]);
    Of(ctx)->Stop(b);
    ctx->budget = 0;
    ctx->exit = EXIT_UNWIND;
}
template <typename T> T HostRead(Context* ctx, uint32_t a) {
    T v{};
    if (!Of(ctx)->mem.Read(a, &v, sizeof v)) Fault(ctx, a, false);
    return v;
}
template <typename T> void HostWrite(Context* ctx, uint32_t a, T v) {
    if (!Of(ctx)->mem.Write(a, &v, sizeof v)) Fault(ctx, a, true);
}
// One instruction the recompiled code left (recomp.h's INTERPRET); the code's budget already counts it. An svc
// leaves as the code's own do; a branch unwinds to r15.
void Interpret(Context* ctx, uint32_t address, uint32_t) {
    Runtime* rt = Of(ctx);
    ++rt->interpreted;
    ctx->r[15] = address;
    std::string err;
    if (!InterpretOne(ctx, &err)) {
        rt->Stop(err);
        ctx->budget = 0;
        ctx->exit = EXIT_UNWIND;
        return;
    }
    if (!ctx->exit && ctx->r[15] != address + (ctx->thumb ? 2 : 4)) ctx->exit = EXIT_UNWIND;
}
Code Lookup(Context* ctx, uint32_t address) { return Of(ctx)->library.Lookup(address); }
} // namespace

Code Library::Lookup(uint32_t address) {
    auto& slot = cache[(address * 0x9E3779B1u) >> 16];
    if (slot.first == address) return slot.second;
    const Entry* end = entries + count;
    const Entry* e = std::lower_bound(entries, end, address, [](const Entry& x, uint32_t a) { return x.address < a; });
    // shortcut: recomp_origins is not checked, so code changed in memory (mods) still runs recompiled; check it to send stale functions to the interpreter
    slot = {address, e != end && e->address == address ? e->code : nullptr};
    return slot.second;
}

Code Library::Containing(uint32_t address) {
    if (no_resume.count(address)) return nullptr;
    const Entry* e = std::upper_bound(entries, entries + count, address, [](uint32_t a, const Entry& x) { return a < x.address; });
    // shortcut: a function larger than 64 KiB, or one with the other set's functions in between, is not found; it
    // runs in the interpreter as before
    for (int back = 0; back < 8 && e != entries; ++back) {
        --e;
        if (address - e->address >= 0x10000) break;
        if ((e->address & 1) == (address & 1)) return e->code;
    }
    return nullptr;
}

Runtime::Runtime() {
    host_ = {HostRead<uint8_t>, HostRead<uint16_t>, HostRead<uint32_t>, HostWrite<uint8_t>, HostWrite<uint16_t>,
             HostWrite<uint32_t>, Interpret, Lookup};
}

Runtime::~Runtime() = default;

void Runtime::Stop(const std::string& why) {
    if (stop.empty()) stop = why;
}

void Runtime::Trace(const char* fmt, ...) {
    if (!trace_) return;
    va_list a;
    va_start(a, fmt);
    std::vfprintf(trace_, fmt, a);
    va_end(a);
    std::fputc('\n', trace_);
}

// -- objects and handles --------------------------------------------------------------------------------------

uint32_t Runtime::NewObject(Kind kind, const std::string& name) {
    Object o;
    o.kind = kind;
    o.name = name;
    objects.push_back(std::move(o));
    return uint32_t(objects.size() - 1);
}

uint32_t Runtime::NewHandle(uint32_t object) {
    objects[object].refs++;
    handles[next_handle] = object;
    return next_handle++;
}

int Runtime::Resolve(uint32_t handle) {
    if (handle == kCurrentThread) {
        return current < 0 ? -1 : int(ThreadObject(uint32_t(current)));
    }
    if (handle == kCurrentProcess) {
        if (process_object_ < 0) { process_object_ = int(NewObject(Kind::Process, "Process")); objects[process_object_].refs++; }
        return process_object_;
    }
    auto it = handles.find(handle);
    return it == handles.end() ? -1 : int(it->second);
}

uint32_t Runtime::ThreadObject(uint32_t id) {
    auto it = thread_objects_.find(id);
    if (it != thread_objects_.end()) return it->second;
    const uint32_t o = NewObject(Kind::Thread, "Thread");
    objects[o].thread = id;
    objects[o].refs++;  // kept for every handle after, so every handle to a thread names the same object
    thread_objects_[id] = o;
    return o;
}

void Runtime::Release(uint32_t object) {
    if (objects[object].refs) objects[object].refs--;
}

void Runtime::CloseHandle(uint32_t handle) {
    auto it = handles.find(handle);
    if (it == handles.end()) return;
    Release(it->second);
    handles.erase(it);
}

// -- threads and scheduling -----------------------------------------------------------------------------------

int Runtime::CreateThread(const std::string& name, uint32_t entry, uint32_t stack, uint32_t arg, uint32_t priority) {
    // shortcut: an ended thread's slot is never reused (Zakuro reuses it); fine while titles make few threads
    auto t = std::make_unique<Thread>();
    t->name = name;
    t->priority = std::min(priority, 0x3Fu);
    t->guest_id = next_guest_id_++;
    if (!free_tls_.empty()) {
        auto low = std::min_element(free_tls_.begin(), free_tls_.end());
        t->tls = *low;
        free_tls_.erase(low);
    } else {
        t->tls = kTlsVaddr + next_tls_++ * kTlsSize;
    }
    Context& c = t->ctx;
    c.r[0] = arg;
    c.r[13] = stack;
    c.r[14] = kThreadExit;
    c.thumb = entry & 1;
    c.r[15] = entry & ~1u;
    c.tls = t->tls;
    c.read_pages = mem.read_pages();
    c.write_pages = mem.write_pages();
    c.vfp = t->vfp;
    c.fpscr = &t->fpscr;
    c.host = &host_;
    c.user = this;
    MapTls(*t);
    threads.push_back(std::move(t));
    reschedule = true;
    return int(threads.size() - 1);
}

void Runtime::MapTls(Thread& t) {
    const uint32_t page = t.tls & ~0xFFFu;
    if (!mem.IsMapped(page)) {
        uint32_t pa = 0;
        if (!mem.Allocate(Region::Base, kPageSize, false, &pa)) { Stop("out of memory for a TLS page"); return; }
        mem.Map(page, pa, kPageSize, true);
    }
    const uint8_t zero[kTlsSize] = {};
    mem.Write(t.tls, zero, kTlsSize);  // the IPC command buffer is in it
}

bool Runtime::OthersRunnable() const {
    for (size_t i = 0; i < threads.size(); ++i)
        if (int(i) != current && threads[i]->Runnable()) return true;
    return false;
}

bool Runtime::IsSignaled(uint32_t object, uint32_t thread) const {
    const Object& o = objects[object];
    switch (o.kind) {
    case Kind::Event: return o.signaled;
    case Kind::Semaphore: return o.count > 0;
    case Kind::Mutex: return o.owner < 0 || o.owner == int(thread);
    case Kind::Thread: return threads[o.thread]->status == Status::Dead;
    default: return true;  // services answer before the svc returns, so a session is never waited on
    }
}

void Runtime::Acquire(uint32_t object, uint32_t thread) {
    Object& o = objects[object];
    if (o.kind == Kind::Event && o.reset == Reset::OneShot) o.signaled = false;
    else if (o.kind == Kind::Semaphore) o.count--;
    else if (o.kind == Kind::Mutex) { o.owner = int(thread); o.locks++; }
}

void Runtime::BeginWait(std::vector<uint32_t> list, bool all, uint64_t timeout) {
    Thread& t = *Current();
    for (uint32_t o : list) objects[o].refs++;  // kept while it waits, whatever happens to the handles
    t.wait_objects = std::move(list);
    t.wait_all = all;
    t.wakeup_at = timeout == kNever ? kNever : cycles + timeout;
    t.wait_result = -1;
    t.status = Status::WaitSync;
    reschedule = true;
}

void Runtime::EndWait(uint32_t id) {
    Thread& t = *threads[id];
    for (uint32_t o : t.wait_objects) Release(o);
    t.wait_objects.clear();
    t.wait_all = false;
    t.wakeup_at = kNever;
    t.on_address = false;
}

void Runtime::SleepCurrent(uint64_t ticks) {
    Thread& t = *Current();
    EndWait(uint32_t(current));
    t.wakeup_at = cycles + ticks;
    t.status = Status::Sleeping;
    reschedule = true;
}

void Runtime::SignalEvent(uint32_t object) {
    Object& o = objects[object];
    if (o.kind != Kind::Event) return;
    if (o.reset == Reset::Pulse) {
        // a pulse wakes what waits on it now and is gone after, lost when nothing does
        bool waited = false;
        for (auto& t : threads)
            if (t->status == Status::WaitSync && std::count(t->wait_objects.begin(), t->wait_objects.end(), object)) waited = true;
        if (!waited) return;
        pulsed_.push_back(object);
    }
    o.signaled = true;
    reschedule = true;
}

bool Runtime::TrySatisfy(uint32_t id) {
    Thread& t = *threads[id];
    if (!t.Blocked()) return false;
    const bool timed_out = t.wakeup_at != kNever && cycles >= t.wakeup_at;
    if (t.status == Status::Sleeping) {
        if (!timed_out) return false;
        EndWait(id);
        t.status = Status::Ready;
        return true;
    }
    if (t.status == Status::WaitSync) {
        int index = -1;
        if (t.wait_all) {
            bool all = true;
            for (uint32_t o : t.wait_objects) all = all && IsSignaled(o, id);
            if (all) index = 0;
        } else {
            for (size_t k = 0; k < t.wait_objects.size() && index < 0; ++k)
                if (IsSignaled(t.wait_objects[k], id)) index = int(k);
        }
        if (index >= 0) {
            if (t.wait_all) for (uint32_t o : t.wait_objects) Acquire(o, id);
            else Acquire(t.wait_objects[size_t(index)], id);
            EndWait(id);
            t.wait_result = index;
            t.status = Status::Ready;
            return true;
        }
    }
    if (timed_out) {  // WaitSync or WaitArbiter (an arbiter's waiters are woken by whoever signals it)
        EndWait(id);
        t.wait_result = -2;
        t.status = Status::Ready;
        return true;
    }
    return false;
}

int Runtime::PickNext() const {
    uint32_t best = ~0u;
    for (auto& t : threads)
        if (t->Runnable()) best = std::min(best, t->priority);
    if (best == ~0u) return -1;
    // the running thread keeps the core unless something strictly more urgent is ready
    if (current >= 0 && threads[current]->status == Status::Running && threads[current]->priority <= best) return current;
    const size_t n = threads.size(), start = current >= 0 ? size_t(current) + 1 : 0;
    for (size_t k = 0; k < n; ++k) {
        const size_t i = (start + k) % n;
        if (threads[i]->Runnable() && threads[i]->priority == best) return int(i);
    }
    return -1;
}

bool Runtime::Schedule() {
    for (uint32_t i = 0; i < threads.size(); ++i) TrySatisfy(i);
    for (uint32_t o : pulsed_) objects[o].signaled = false;
    pulsed_.clear();
    if (current >= 0 && !threads[current]->Runnable()) threads[current]->waited = true;
    int next = PickNext();
    // the console runs strictly by priority, but a thread spinning on work another does (where ours answer at
    // once) would hang: one that runs this long without waiting shares the core with the others ready
    if (next >= 0) {
        Thread& t = *threads[next];
        if (t.waited) { t.waited = false; t.running_since = cycles; }
        if (cycles - std::min(cycles, t.running_since) > kStarvation) {
            relief_ = !relief_;
            if (relief_) {
                int other = -1;
                for (size_t i = 0; i < threads.size(); ++i)
                    if (int(i) != next && threads[i]->Runnable() && threads[i]->priority >= t.priority &&
                        (other < 0 || threads[i]->priority < threads[other]->priority)) other = int(i);
                if (other >= 0) next = other;
            }
        }
    }
    if (next >= 0) {
        Thread& t = *threads[next];
        if (t.waited) { t.waited = false; t.running_since = cycles; }
    }
    if (next >= 0 && next == current) { threads[current]->status = Status::Running; return false; }
    if (current >= 0 && threads[current]->status == Status::Running) threads[current]->status = Status::Ready;
    if (next >= 0) {
        threads[next]->status = Status::Running;
        threads[next]->ctx.exclusive = 0;  // a reservation never survives a switch
    }
    const bool switched = next != current;
    current = next;
    return switched;
}

uint64_t Runtime::NextEvent() const {
    uint64_t best = kNever;
    for (auto& t : threads)
        if (t->Blocked()) best = std::min(best, t->wakeup_at);
    return best;
}

void Runtime::EndThread(uint32_t id) {
    EndWait(id);
    Thread& t = *threads[id];
    t.status = Status::Dead;
    t.wait_result = -1;
    t.wait_svc = 0;
    free_tls_.push_back(t.tls);
    for (Object& o : objects)  // its mutexes go to whoever waits on them
        if (o.kind == Kind::Mutex && o.owner == int(id)) { o.owner = -1; o.locks = 0; }
    if (current == int(id)) current = -1;
    reschedule = true;
}

void Runtime::ApplyWaitResult() {
    Thread* t = Current();
    if (!t || t->wait_result == -1 || !t->wait_svc) return;
    if (t->wait_result == -2) t->ctx.r[0] = kResultTimeout;
    else {
        t->ctx.r[0] = 0;
        if (t->wait_svc == 0x25) t->ctx.r[1] = uint32_t(t->wait_result);
    }
    t->wait_result = -1;
    t->wait_svc = 0;
}

// -- the run loop ---------------------------------------------------------------------------------------------

namespace {
// Developer hooks for the SMT IV tours (tools/smt4_map_tour), read from the environment, off when unset:
//   PRM_CTR_POKE="ADDR:SIZE=VALUE@FRAME[-END];..." writes VALUE (SIZE 1, 2 or 4 bytes, hex addresses; ADDR may be
//   *BASE+OFF, the word at BASE plus OFF) at the start of each frame FRAME..END; PRM_CTR_DUMPMEM="FRAME=path;..." writes every mapped page below 0x20000000 at
//   the start of FRAME as (u32 address, 4096 bytes) records; PRM_CTR_DRAW="FROM-TO;..." draws only those frames
//   (the others skipped as --fast-until skips them). Not a player feature.
void DebugHooks(Memory& mem, gpu::Pica* pica, uint64_t frame) {
    static const char* poke = std::getenv("PRM_CTR_POKE");
    static const char* dump = std::getenv("PRM_CTR_DUMPMEM");
    static const char* draw = std::getenv("PRM_CTR_DRAW");
    if (draw && pica) {
        bool on = false;
        unsigned long long from = 0, to = 0;
        for (const char* p = draw; std::sscanf(p, "%llu-%llu", &from, &to) == 2; ++p) {
            on |= frame >= from && frame <= to;
            if (!(p = std::strchr(p, ';'))) break;
        }
        pica->skip_draws = !on;
    }
    for (const char* p = poke; p && *p;) {
        unsigned addr = 0, offset = 0, size = 0, value = 0;
        unsigned long long from = 0, to = 0;
        int n = 0;
        const bool pointer = *p == '*';  // *BASE+OFF: the word at BASE plus OFF
        if (pointer && std::sscanf(p, "*%x+%x:%u=%x@%llu%n", &addr, &offset, &size, &value, &from, &n) < 5) break;
        if (!pointer && std::sscanf(p, "%x:%u=%x@%llu%n", &addr, &size, &value, &from, &n) < 4) break;
        p += n;
        if (pointer) addr = mem.Read32(addr) + offset;
        to = from;
        if (*p == '-') { to = std::strtoull(p + 1, const_cast<char**>(&p), 10); }
        if (frame >= from && frame <= to && (size == 1 || size == 2 || size == 4)) mem.Write(addr, &value, size, true);
        while (*p && *p != ';') ++p;
        if (*p) ++p;
    }
    for (const char* p = dump; p && *p;) {
        unsigned long long at = 0;
        int n = 0;
        if (std::sscanf(p, "%llu=%n", &at, &n) < 1 || !n) break;
        p += n;
        const char* end = p;
        while (*end && *end != ';') ++end;
        if (at == frame) {
            if (FILE* f = std::fopen(std::string(p, end).c_str(), "wb")) {
                uint8_t page[kPageSize];
                for (uint32_t va = 0x00100000; va < 0x20000000; va += kPageSize)
                    if (mem.IsMapped(va) && mem.Read(va, page, kPageSize)) { std::fwrite(&va, 4, 1, f); std::fwrite(page, 1, kPageSize, f); }
                std::fclose(f);
            }
        }
        p = *end ? end + 1 : end;
    }
}
} // namespace

bool Runtime::RunFrame() {
    DebugHooks(mem, pica.get(), frames);
    HidUpdate();
    const uint64_t deadline = next_frame_;
    while (cycles < deadline && stop.empty()) Step(deadline);
    if (!stop.empty()) return false;
    next_frame_ = cycles + kCyclesPerFrame;
    EndFrame();
    return stop.empty();
}

void Runtime::Step(uint64_t deadline) {
    if (cycles >= next_frame_) { next_frame_ = cycles + kCyclesPerFrame; EndFrame(); }
    if (cycles >= next_audio_) { next_audio_ = cycles + kCyclesPerAudioFrame; AudioFrame(); }
    if (reschedule || current < 0) {
        reschedule = false;
        Schedule();
        ApplyWaitResult();
    }
    if (current < 0) {  // every thread waits: on to the next thing due
        uint64_t limit = deadline;
        if (dsp_running) limit = std::min(limit, next_audio_);
        const uint64_t event = NextEvent();
        cycles = event != kNever && event > cycles ? std::min(event, limit) : limit;
        reschedule = true;
        return;
    }
    Thread& t = *Current();
    if (t.ctx.r[15] == kThreadExit) { EndThread(uint32_t(current)); return; }
    const auto t0 = std::chrono::steady_clock::now();
    RunCode(deadline);
    cpu_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    if (!stop.empty()) return;
    if (t.ctx.exit == EXIT_SVC) Svc(t.ctx.svc);
    if (cycles >= next_preempt_) { next_preempt_ = cycles + kPreemptInterval; reschedule = true; }
}

void Runtime::RunCode(uint64_t deadline) {
    Context& ctx = Current()->ctx;
    // where generated code stopped for its budget or the interpreter branched, r15 may be one of a function's
    // blocks: the function goes on from there (Library::Containing)
    bool resume = ctx.exit == EXIT_BUDGET;
    ctx.exit = EXIT_NONE;
    uint64_t limit = std::min({next_frame_, next_audio_, deadline});
    const uint64_t event = NextEvent();
    if (event != kNever) {
        if (event <= cycles) { reschedule = true; return; }
        limit = std::min(limit, event);
    }
    if (OthersRunnable()) limit = std::min(limit, next_preempt_);
    const uint64_t budget = std::max<uint64_t>(limit - std::min(limit, cycles), 1);
    ctx.budget = int32_t(std::min<uint64_t>(budget, 0x7FFFFFFF));
    // recompiled code where the library has an entry, or one of its functions' blocks; else the interpreter one
    // instruction at a time until r15 reaches one. A block longer than the budget left waits for the next slice
    // rather than run in the interpreter as on Zakuro (a movie decoder's blocks are hundreds of instructions
    // long, and the interpreter is about 20 times slower).
    constexpr int32_t kOverrun = 65536;
    int32_t overrun = 0;
    bool declined = false;
    bool jumped = false;  // the last step went somewhere on purpose: code returned or jumped, or a call was interpreted
    std::string err;
    while (ctx.budget > 0 && stop.empty() && ctx.r[15] != kThreadExit) {
        const uint32_t at = ctx.r[15] | ctx.thumb;
        Code code = declined ? nullptr : library.Lookup(at);
        const bool inside = !code && !declined && resume;
        if (inside) code = library.Containing(at);
        declined = false;
        ctx.exit = EXIT_NONE;
        if (code) {
            const int32_t before = ctx.budget;
            ctx.depth = 0;
            code(&ctx);
            if (ctx.exit == EXIT_SVC) break;
            const bool stuck = ctx.budget == before && (ctx.r[15] | ctx.thumb) == at;
            if (inside && ctx.exit == EXIT_UNWIND && stuck) {  // not one of its blocks after all
                library.no_resume.insert(at);
                declined = true;
                continue;
            }
            if (ctx.exit == EXIT_BUDGET && stuck) {
                // its block is longer than the budget left: the slice ends here, a little early, and the block
                // runs whole in the next one; one longer than a whole slice runs over it
                if (ctx.budget < int64_t(budget) + overrun) { ctx.budget = 0; break; }
                if (!overrun) { overrun = kOverrun; ctx.budget += kOverrun; continue; }
            }
            declined = ctx.exit == EXIT_BUDGET && ctx.budget == before;
            jumped = ctx.exit != EXIT_BUDGET;
            resume = ctx.exit == EXIT_BUDGET;
            continue;
        }
        resume = false;
        // a place the library has no entry for, reached through a function pointer, a jump table or a return: a
        // hint for the next preparation (prepare.h). Not where a budget stop left off, which is mid-block.
        if (jumped) missed.insert(ctx.r[15] | ctx.thumb);
        const uint32_t pc = ctx.r[15], next = pc + (ctx.thumb ? 2 : 4), link = next | ctx.thumb;
        ++interpreted;
        --ctx.budget;
        camera.Step(mem, pc);  // the hooks of kCodePatches, where that code is interpreted
        if (!InterpretOne(&ctx, &err)) { Stop(err); break; }
        if (ctx.exit == EXIT_SVC) break;
        jumped = ctx.r[14] == link && ctx.r[15] != next;  // bl / blx
        resume = ctx.r[15] != next;
    }
    cycles += budget + uint64_t(overrun) - uint64_t(std::max<int32_t>(ctx.budget, 0));
    if (event != kNever && cycles >= event) reschedule = true;
}

// -- svcs -------------------------------------------------------------------------------------------------------

void Runtime::Svc(uint32_t n) {
    Thread& t = *Current();
    uint32_t* r = t.ctx.r;
    ++svcs;
    Trace("[%s] svc 0x%02X r0=%08X r1=%08X r2=%08X r3=%08X @0x%08X lr 0x%08X", t.name.c_str(), n, r[0], r[1], r[2], r[3],
          r[15] - (t.ctx.thumb ? 4 : 8), r[14]);
    auto bad_handle = [&](uint32_t h) { r[0] = kInvalidHandle; (void)h; };
    auto make = [&](Kind k, const char* name) { r[0] = 0; r[1] = NewHandle(NewObject(k, name)); return r[1]; };
    switch (n) {
    case 0x01: {  // ControlMemory(op, addr0, addr1, size, permission) -> address
        const uint32_t op = r[0] & 0xFF, a0 = r[1], a1 = r[2], size = r[3];
        const bool linear = r[0] & 0x10000;
        if (size & 0xFFF) { r[0] = kMisalignedSize; break; }
        uint32_t pa = 0;
        if (op == 3 && linear) {  // the linear heap: virtual = physical - FCRAM + its base, which titles rely on
            if (!mem.Allocate(Region::Application, size, false, &pa)) { r[0] = kOutOfMemory; break; }
            const uint32_t va = linear_base + (pa - kFcramPaddr);
            mem.Map(va, pa, size, true);
            r[0] = 0; r[1] = va;
        } else if (op == 3) {
            const uint32_t va = a0 ? a0 : heap_top;
            if (!mem.Allocate(Region::Application, size, true, &pa)) { r[0] = kOutOfMemory; break; }
            mem.Map(va, pa, size, true);
            heap_top = std::max(heap_top, va + size);
            r[0] = 0; r[1] = va;
        } else if (op == 1) {  // free: the pages behind the range go back
            for (uint32_t off = 0; off < size; off += kPageSize)
                if (uint32_t p = mem.PhysicalOf(a0 + off)) mem.Free(p, kPageSize);
            mem.Unmap(a0, size);
            r[0] = 0; r[1] = a0;
        } else if (op == 4) {  // map: mirror the pages behind addr1 at addr0
            r[0] = 0;
            for (uint32_t off = 0; off < size && !r[0]; off += kPageSize) {
                const uint32_t p = mem.PhysicalOf(a1 + off);
                if (p) mem.Map(a0 + off, p, kPageSize, true);
                else r[0] = kInvalidAddress;
            }
            r[1] = a0;
        } else if (op == 5) {
            mem.Unmap(a0, size);
            r[0] = 0; r[1] = a0;
        } else if (op == 6 || op == 2) {  // protect / reserve: nothing enforces permissions
            r[0] = 0; r[1] = a0;
        } else {
            r[0] = kInvalidEnum;
        }
        break;
    }
    case 0x08: {  // CreateThread(priority, entry, arg, stack top, processor) -> handle
        char name[24];
        std::snprintf(name, sizeof name, "thread%u", next_guest_id_);
        const int id = CreateThread(name, r[1], r[3], r[2], r[0]);
        r[0] = 0;
        r[1] = NewHandle(ThreadObject(uint32_t(id)));
        break;
    }
    case 0x03: Stop(jump_to_self ? "the game restarts" : "the game exited"); break;  // ExitProcess
    case 0x09: EndThread(uint32_t(current)); break;
    case 0x0A: {  // SleepThread(ns)
        const uint64_t ns = r[0] | uint64_t(r[1]) << 32;
        uint64_t ticks = ns ? NanosToTicks(ns) : 0;
        r[0] = 0;
        if (!ns) {
            if (OthersRunnable()) ticks = kYieldTicks;
            else if (NextEvent() <= cycles) ticks = 0;
            else { t.running_since = cycles; break; }  // nobody else can take the core: a no-op
        }
        SleepCurrent(ticks);
        break;
    }
    case 0x0B: case 0x0C: {  // Get/SetThreadPriority
        const uint32_t h = n == 0x0B ? r[1] : r[0];
        const int o = Resolve(h);
        if (o < 0 || objects[o].kind != Kind::Thread) { bad_handle(h); break; }
        if (n == 0x0B) r[1] = threads[objects[o].thread]->priority;
        else { threads[objects[o].thread]->priority = std::min(r[1], 0x3Fu); reschedule = true; }
        r[0] = 0;
        break;
    }
    case 0x13: {  // CreateMutex(locked)
        const bool locked = r[1] != 0;
        const uint32_t h = make(Kind::Mutex, "Mutex");
        if (locked) { Object& o = objects[handles[h]]; o.owner = current; o.locks = 1; }
        break;
    }
    case 0x14: {  // ReleaseMutex
        const int o = Resolve(r[0]);
        if (o < 0 || objects[o].kind != Kind::Mutex) { bad_handle(r[0]); break; }
        Object& m = objects[o];
        if (m.locks) m.locks--;
        if (!m.locks) { m.owner = -1; reschedule = true; }
        r[0] = 0;
        break;
    }
    case 0x15: {  // CreateSemaphore(initial, max)
        const int32_t initial = int32_t(r[1]), max = int32_t(r[2]);
        const uint32_t h = make(Kind::Semaphore, "Semaphore");
        objects[handles[h]].count = initial;
        objects[handles[h]].max = max;
        break;
    }
    case 0x16: {  // ReleaseSemaphore(handle, count) -> previous count
        const int o = Resolve(r[1]);
        if (o < 0 || objects[o].kind != Kind::Semaphore) { bad_handle(r[1]); break; }
        Object& s = objects[o];
        const int32_t previous = s.count;
        s.count = std::min(s.count + int32_t(r[2]), s.max);
        reschedule = true;
        r[0] = 0; r[1] = uint32_t(previous);
        break;
    }
    case 0x17: {  // CreateEvent(reset type)
        const uint32_t type = r[1];
        const uint32_t h = make(Kind::Event, "Event");
        objects[handles[h]].reset = type == 1 ? Reset::Sticky : type == 2 ? Reset::Pulse : Reset::OneShot;
        break;
    }
    case 0x18: case 0x19: {  // SignalEvent / ClearEvent
        const int o = Resolve(r[0]);
        if (o < 0) { bad_handle(r[0]); break; }
        if (n == 0x18) SignalEvent(uint32_t(o));
        else if (objects[o].kind == Kind::Event) objects[o].signaled = false;
        r[0] = 0;
        break;
    }
    case 0x1F: {  // MapMemoryBlock(handle, address, permission, other permission)
        const int o = Resolve(r[0]);
        if (o < 0 || objects[o].kind != Kind::SharedMemory) { bad_handle(r[0]); break; }
        Object& b = objects[o];
        uint32_t va = r[1];
        if (!va && b.address) va = b.address;
        if (!va) {  // the kernel picks: the first place in the shared region the whole block fits
            va = kSharedMemoryVaddr;
            for (bool free = false; !free; va += free ? 0 : kPageSize) {
                free = true;
                for (uint32_t off = 0; off < b.size && free; off += kPageSize) free = !mem.IsMapped(va + off);
            }
        }
        mem.Map(va, b.paddr, (b.size + 0xFFF) & ~0xFFFu, true);
        if (int(o) == gsp_block) gsp_address = va;
        r[0] = 0;
        break;
    }
    case 0x21: make(Kind::Arbiter, "AddressArbiter"); break;
    case 0x22: {  // ArbitrateAddress(arbiter, address, type, value, timeout)
        const int o = Resolve(r[0]);
        const uint32_t address = r[1], type = r[2];
        const int32_t value = int32_t(r[3]);
        const int64_t timeout = int64_t(r[4] | uint64_t(r[5]) << 32);
        if (type > 4) { r[0] = kInvalidEnum; break; }
        if (o < 0 || objects[o].kind != Kind::Arbiter) { bad_handle(r[0]); break; }
        r[0] = 0;
        auto& waiters = objects[o].waiters;
        if (type == 0) {  // signal: wake up to `value` threads parked on the address, all when negative
            int woken = 0;
            std::vector<uint32_t> wake;
            for (auto it = waiters.begin(); it != waiters.end();) {
                if (it->second != address) { ++it; continue; }
                Thread& p = *threads[it->first];
                // a thread whose wait timed out, or that ended, left its entry behind; it goes without counting
                if (p.status != Status::WaitArbiter || !p.on_address || p.wait_address != address ||
                    std::count(wake.begin(), wake.end(), it->first)) { it = waiters.erase(it); continue; }
                if (value < 0 || woken < value) { ++woken; wake.push_back(it->first); it = waiters.erase(it); }
                else ++it;
            }
            for (uint32_t w : wake) {
                EndWait(w);
                threads[w]->wait_result = 0;
                threads[w]->status = Status::Ready;
            }
            reschedule = true;
            break;
        }
        // the waits compare the word at the address with the value and only wait when it is smaller
        const int32_t now = int32_t(mem.Read32(address));
        if (now >= value) break;
        if (type == 2 || type == 4) mem.Write32(address, uint32_t(now - 1));
        waiters.push_back({uint32_t(current), address});
        EndWait(uint32_t(current));
        t.wait_address = address;
        t.on_address = true;
        t.wakeup_at = (type >= 3 && timeout >= 0) ? cycles + NanosToTicks(uint64_t(timeout)) : kNever;
        t.status = Status::WaitArbiter;
        t.wait_svc = 0x22;
        reschedule = true;
        break;
    }
    case 0x23: CloseHandle(r[0]); r[0] = 0; break;
    case 0x24: case 0x25: {  // WaitSynchronization1(handle, timeout) / N(timeout lo, handles, count, all, timeout hi)
        std::vector<uint32_t> list;
        const uint32_t count = n == 0x24 ? 1 : r[2];
        const bool all = n == 0x25 && r[3];
        const int64_t timeout = int64_t(n == 0x24 ? r[2] | uint64_t(r[3]) << 32 : r[0] | uint64_t(r[4]) << 32);
        bool ok = true;
        for (uint32_t i = 0; i < count && ok; ++i) {
            const uint32_t h = n == 0x24 ? r[0] : mem.Read32(r[1] + i * 4);
            const int o = Resolve(h);
            if (o < 0) ok = false;
            else list.push_back(uint32_t(o));
        }
        if (!ok) { r[0] = kInvalidHandle; break; }
        int index = -1;
        if (all) {
            bool every = true;
            for (uint32_t o : list) every = every && IsSignaled(o, uint32_t(current));
            if (every) index = 0;
        } else {
            for (size_t k = 0; k < list.size() && index < 0; ++k)
                if (IsSignaled(list[k], uint32_t(current))) index = int(k);
        }
        if (index >= 0) {
            if (all) for (uint32_t o : list) Acquire(o, uint32_t(current));
            else Acquire(list[size_t(index)], uint32_t(current));
            r[0] = 0;
            if (n == 0x25) r[1] = uint32_t(index);
            break;
        }
        if (timeout == 0) { r[0] = kResultTimeout; break; }
        BeginWait(std::move(list), all, timeout > 0 ? NanosToTicks(uint64_t(timeout)) : kNever);
        t.wait_svc = n;
        break;
    }
    case 0x27: {  // DuplicateHandle(handle)
        const int o = Resolve(r[1]);
        if (o < 0) { bad_handle(r[1]); break; }
        r[0] = 0;
        r[1] = NewHandle(uint32_t(o));
        break;
    }
    case 0x28:  // GetSystemTick; the call itself takes as long as on the console
        r[0] = uint32_t(cycles);
        r[1] = uint32_t(cycles >> 32);
        cycles += kSystemTickCost;
        break;
    case 0x2B: {  // GetProcessInfo(process, type) -> s64: the memory used, or where the linear heap is
        uint64_t v = 0;
        if (r[2] == 0 || r[2] == 2) v = mem.RegionUsed(Region::Application);
        else if (r[2] == 20) v = uint32_t(kFcramPaddr - linear_base);  // physical - virtual of the linear heap
        else { Stop("GetProcessInfo type " + std::to_string(r[2]) + " is not implemented"); break; }
        r[0] = 0; r[1] = uint32_t(v); r[2] = uint32_t(v >> 32);
        break;
    }
    case 0x2D: {  // ConnectToPort(name)
        const std::string name = mem.ReadCString(r[1], 12);
        if (name != "srv:") { Stop("ConnectToPort(\"" + name + "\") is not implemented"); break; }
        make(Kind::Port, name.c_str());
        break;
    }
    case 0x32: {  // SendSyncRequest(session)
        const int o = Resolve(r[0]);
        if (o < 0 || (objects[o].kind != Kind::Session && objects[o].kind != Kind::Port)) { bad_handle(r[0]); break; }
        r[0] = 0;
        ++requests;
        Request(objects[uint32_t(o)]);
        // on the console the service runs elsewhere while the thread waits for its reply
        if (stop.empty() && Current() == &t && t.status == Status::Running) SleepCurrent(kRequestTicks);
        break;
    }
    case 0x35: r[0] = 0; r[1] = 0x22; break;  // GetProcessId
    case 0x37: {  // GetThreadId(handle)
        const int o = Resolve(r[1]);
        if (o < 0 || objects[o].kind != Kind::Thread) { bad_handle(r[1]); break; }
        r[0] = 0;
        r[1] = threads[objects[o].thread]->guest_id;
        break;
    }
    case 0x38: make(Kind::ResourceLimit, "ResourceLimit"); break;
    case 0x39: case 0x3A: {  // GetResourceLimitLimitValues / CurrentValues(values, handle, names, count)
        const bool cur = n == 0x3A;
        for (uint32_t i = 0; i < r[3]; ++i) {
            const uint32_t name = mem.Read32(r[2] + i * 4);
            uint64_t live = 0;
            for (auto& th : threads) live += th->status != Status::Dead;
            int64_t v = 0;
            switch (name) {
            case 0: v = 0x18; break;
            case 1: v = cur ? mem.RegionUsed(Region::Application) : mem.RegionSize(Region::Application); break;
            case 2: v = cur ? int64_t(live) : 128; break;
            case 3: v = cur ? 0 : 128; break;
            case 4: v = cur ? 0 : 64; break;
            case 5: v = cur ? 0 : 32; break;
            case 6: v = cur ? 0 : 16; break;
            case 7: v = cur ? 0 : 32; break;
            case 8: v = cur ? 0 : 8; break;
            }
            mem.Write32(r[0] + i * 8, uint32_t(v));
            mem.Write32(r[0] + i * 8 + 4, uint32_t(uint64_t(v) >> 32));
        }
        r[0] = 0;
        break;
    }
    case 0x3C: Stop("the game called svcBreak (" + std::to_string(r[0]) + ")"); break;
    case 0x3D: {  // OutputDebugString(text, length)
        std::vector<char> s(std::min(r[1], 0x1000u));
        mem.Read(r[0], s.data(), uint32_t(s.size()));
        Trace("[guest] %.*s", int(s.size()), s.data());
        r[0] = 0;
        break;
    }
    default: {
        char b[64];
        std::snprintf(b, sizeof b, "svc 0x%02X is not implemented", n);
        Stop(b);
    }
    }
}

} // namespace personarm::ctr
