// Tests for src/ctr/runtime: the memory map and page tables, IPC words, the RomFS builder, and the kernel and
// srv: driven by a tiny "library" of host functions standing in for recompiled code. No game data.
#undef NDEBUG
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "ctr/runtime/runtime.h"

using namespace personarm::ctr;

static int g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

static void TestMemory() {
    auto m = std::make_unique<Memory>();
    uint32_t a = 0, b = 0, top = 0;
    CHECK(m->Allocate(Region::Application, 0x2000, false, &a) && a == kFcramPaddr);
    CHECK(m->Allocate(Region::Application, 0x1000, false, &b) && b == kFcramPaddr + 0x2000);
    CHECK(m->Allocate(Region::Application, 0x1000, true, &top) && top == kFcramPaddr + kAppBytes - 0x1000);
    CHECK(m->RegionUsed(Region::Application) == 0x4000);
    m->Free(a, 0x2000);
    CHECK(m->RegionUsed(Region::Application) == 0x2000);
    uint32_t base = 0;
    CHECK(m->Allocate(Region::Base, 0x1000, false, &base) && base == kFcramPaddr + 96 * 1024 * 1024);
    CHECK(!m->Allocate(Region::Application, kAppBytes, false, &a));  // two pages are taken

    // two pages mapped out of order, a read-only one after them
    m->Map(0x00100000, b, 0x1000, true);
    m->Map(0x00101000, top, 0x1000, true);
    m->Map(0x00102000, base, 0x1000, false);
    CHECK(m->PhysicalOf(0x00101004) == top + 4 && m->PhysicalOf(0x00103000) == 0);
    CHECK(m->read_pages()[0x100] == m->HostOf(b) && m->write_pages()[0x102] == nullptr && m->read_pages()[0x102] != nullptr);
    const uint32_t v = 0xA1B2C3D4;
    CHECK(m->Write(0x00100FFE, &v, 4));  // across the page boundary
    CHECK(m->Read32(0x00100FFE) == v);
    CHECK(m->HostOf(b)[0xFFF] == 0xC3 && m->HostOf(top)[0] == 0xB2);
    CHECK(!m->Write(0x00102000, &v, 4));          // read-only to the game
    CHECK(m->Write(0x00102000, &v, 4, true));     // the loader's own write
    CHECK(m->Read32(0x00102000) == v);
    uint32_t out = 1;
    CHECK(!m->Read(0x00103000, &out, 4) && out == 0);  // unmapped
    m->Unmap(0x00101000, 0x1000);
    CHECK(!m->IsMapped(0x00101000) && m->read_pages()[0x101] == nullptr);
    const char s[] = "srv:";
    m->Write(0x00100010, s, sizeof s);
    CHECK(m->ReadCString(0x00100010, 8) == "srv:");
}

static void TestIpc() {
    CHECK(IpcHeader(0x0005, 4, 0) == 0x00050100);
    CHECK(IpcHeader(0x0802, 7, 2) == 0x080201C2);
    CHECK(NanosToTicks(1000000000) == kCpuHz);
    CHECK(NanosToTicks(39000) == 10456);
}

static uint32_t U32(const std::vector<uint8_t>& v, size_t o) { uint32_t x; std::memcpy(&x, &v[o], 4); return x; }

static void TestRomFs() {
    const std::vector<uint8_t> hello = {'h', 'i'};
    const std::vector<uint8_t> rom = BuildRomFs({{"a.txt", hello}, {"bb.txt", std::vector<uint8_t>(3, 7)}});
    CHECK(U32(rom, 0) == 0x28);
    const uint32_t dir_hash = U32(rom, 4), dir_meta = U32(rom, 0xC), file_hash = U32(rom, 0x14), file_meta = U32(rom, 0x1C);
    const uint32_t data = U32(rom, 0x24);
    CHECK(dir_hash == 0x28 && U32(rom, 8) == 3 * 4);  // three buckets at least
    CHECK(data % 16 == 0 && U32(rom, 0x18) == 3 * 4);
    // the nameless directory under the root holds the first file
    CHECK(U32(rom, dir_meta + 0x18) == 0 && U32(rom, dir_meta + 0x18 + 0xC) == 0);
    // "a.txt" is found through its hash: h = parent ^ 123456789, then ror 5 and xor per UTF-16 unit
    uint32_t h = 0x18 ^ 123456789u;
    for (char c : std::string("a.txt")) h = ((h >> 5) | (h << 27)) ^ uint8_t(c);
    uint32_t entry = U32(rom, file_hash + (h % 3) * 4);
    while (entry != 0 && entry != ~0u) entry = U32(rom, file_meta + entry + 0x18);  // along the bucket's chain
    CHECK(entry == 0);
    const uint32_t f = file_meta + entry;
    CHECK(U32(rom, f) == 0x18 && U32(rom, f + 0x1C) == 10);  // parent, name length in bytes
    CHECK(rom[data + U32(rom, f + 8)] == 'h' && U32(rom, f + 0x10) == 2);
    const uint32_t second = file_meta + U32(rom, f + 4);
    CHECK(U32(rom, second + 0x10) == 3 && (data + U32(rom, second + 8)) % 16 == 0 && rom[data + U32(rom, second + 8)] == 7);
}

// -- a tiny program: each "block" is a host function, ending in an svc as recompiled code does --------------------

static Runtime* g_rt;
static uint32_t g_tls;
static void Svc(Context* c, uint32_t n, uint32_t next) {
    c->svc = n;
    c->exit = EXIT_SVC;
    c->r[15] = next;
    c->budget -= 4;
}
static void Ipc(Context* c, std::initializer_list<uint32_t> words) {
    uint32_t i = 0;
    for (uint32_t w : words) g_rt->mem.Write32(c->tls + kIpcOffset + 4 * i++, w);
}
// 0x100000: GetSystemTick, then CreateAddressArbiter
static void B0(Context* c) { Svc(c, 0x28, 0x100004); }
static void B1(Context* c) { c->r[5] = c->r[0]; Svc(c, 0x21, 0x100008); }
// 0x100008: ConnectToPort("srv:"), the name at 0x00200000
static void B2(Context* c) { c->r[6] = c->r[1]; c->r[1] = 0x00200000; Svc(c, 0x2D, 0x10000C); }
// 0x10000C: srv:RegisterClient, then GetServiceHandle("fs:USER")
static void B3(Context* c) { c->r[7] = c->r[1]; Ipc(c, {IpcHeader(1, 0, 2), 0x20, 0}); c->r[0] = c->r[7]; Svc(c, 0x32, 0x100010); }
static void B4(Context* c) {
    g_tls = c->tls;
    c->r[8] = g_rt->mem.Read32(c->tls + kIpcOffset + 4);  // RegisterClient's result
    const char name[8] = {'f', 's', ':', 'U', 'S', 'E', 'R', 0};
    uint32_t w[2];
    std::memcpy(w, name, 8);
    Ipc(c, {IpcHeader(5, 4, 0), w[0], w[1], 7, 0});
    c->r[0] = c->r[7];
    Svc(c, 0x32, 0x100014);
}
// 0x100014: an svc nobody implemented
static void B5(Context* c) { Svc(c, 0x7E, 0x100018); }
// 0x200000: a thread that sleeps, then ends
static void T0(Context* c) { c->r[0] = 1000; c->r[1] = 0; Svc(c, 0x0A, 0x200004); }
static void T1(Context* c) { c->r[15] = kThreadExit; c->exit = EXIT_UNWIND; c->budget -= 1; }

static void TestKernel() {
    static const Entry entries[] = {{0x100000, B0}, {0x100004, B1}, {0x100008, B2}, {0x10000C, B3},
                                    {0x100010, B4}, {0x100014, B5}, {0x200000, T0}, {0x200004, T1}};
    auto rt = std::make_unique<Runtime>();
    g_rt = rt.get();
    rt->library.entries = entries;
    rt->library.count = sizeof entries / sizeof entries[0];
    CHECK(rt->library.Lookup(0x100008) == B2 && rt->library.Lookup(0x100009) == nullptr && rt->library.Lookup(0x100008) == B2);
    uint32_t pa = 0;
    CHECK(rt->mem.Allocate(Region::Application, 0x2000, true, &pa));
    rt->mem.Map(0x00200000, pa, 0x1000, false);
    rt->mem.Map(kStackTop - 0x1000, pa + 0x1000, 0x1000, true);
    rt->mem.Write(0x00200000, "srv:", 5, true);
    const int main = rt->CreateThread("main", 0x100000, kStackTop, 0, 0x30);
    rt->CreateThread("thread1", 0x200000, kStackTop - 0x800, 0, 0x31);
    CHECK(main == 0 && rt->threads[0]->tls == kTlsVaddr && rt->threads[1]->tls == kTlsVaddr + kTlsSize);
    char path[] = "unit_test_ctr_runtime.trace";
    FILE* trace = std::fopen(path, "w");
    CHECK(trace);
    rt->SetTrace(trace);
    for (int i = 0; i < 3 && rt->RunFrame();) ++i;
    std::fclose(trace);

    Thread& t = *rt->threads[0];
    CHECK(rt->stop == "svc 0x7E is not implemented");
    CHECK(t.ctx.r[6] == 0x10000);  // the arbiter, the first handle
    CHECK(t.ctx.r[7] == 0x10001);  // srv:
    CHECK(t.ctx.r[8] == 0);        // RegisterClient succeeded
    const uint32_t reply = g_tls + kIpcOffset;
    CHECK(rt->mem.Read32(reply) == IpcHeader(5, 1, 2) && rt->mem.Read32(reply + 4) == 0 && rt->mem.Read32(reply + 12) == 0x10002);
    CHECK(rt->svcs == 7 && rt->requests == 2);
    // the other thread ran in between: it slept, woke and ended
    CHECK(rt->threads[1]->status == Status::Dead);

    std::string log;
    FILE* f = std::fopen(path, "r");
    for (int c; (c = std::fgetc(f)) != EOF;) log += char(c);
    std::fclose(f);
    std::remove(path);
    CHECK(log.find("[main] svc 0x28 r0=") == 0);
    CHECK(log.find("IPC srv: cmd 0x0001 (0 normal, 2 translate)") != std::string::npos);
    CHECK(log.find("srv:GetServiceHandle(\"fs:USER\") -> 0x10002") != std::string::npos);
    CHECK(log.find("[thread1] svc 0x0A") != std::string::npos);

    // a jump to code the library does not have goes to the interpreter, which stops on an unmapped page
    auto rt2 = std::make_unique<Runtime>();
    g_rt = rt2.get();
    rt2->library.entries = entries;
    rt2->library.count = 1;
    rt2->CreateThread("main", 0x100000, kStackTop, 0, 0x30);
    for (int i = 0; i < 3 && rt2->RunFrame();) ++i;
    CHECK(rt2->stop.find("branch to unmapped 0x00100004") == 0);
}

int main() {
    TestMemory();
    TestIpc();
    TestRomFs();
    TestKernel();
    std::printf("unit_test_ctr_runtime: %d checks passed\n", g_checks);
    return 0;
}
