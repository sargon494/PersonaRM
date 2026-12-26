// Tests for src/ctr/runtime: the memory map and page tables, IPC words, the RomFS builder, and the kernel and
// srv: driven by a tiny "library" of host functions standing in for recompiled code; hid:USER, the input script
// and a save archive (on a temporary folder) driven through their IPC requests. No game data.
#undef NDEBUG
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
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
    // the root, the only directory, holds the first file
    CHECK(U32(rom, 0x10) == 0x18 && U32(rom, dir_meta) == 0 && U32(rom, dir_meta + 0xC) == 0);
    // "a.txt" is found through its hash: h = parent ^ 123456789, then ror 5 and xor per UTF-16 unit
    uint32_t h = 0 ^ 123456789u;
    for (char c : std::string("a.txt")) h = ((h >> 5) | (h << 27)) ^ uint8_t(c);
    uint32_t entry = U32(rom, file_hash + (h % 3) * 4);
    while (entry != 0 && entry != ~0u) entry = U32(rom, file_meta + entry + 0x18);  // along the bucket's chain
    CHECK(entry == 0);
    const uint32_t f = file_meta + entry;
    CHECK(U32(rom, f) == 0 && U32(rom, f + 0x1C) == 10);  // parent, name length in bytes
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

// 0x300000: a linear heap block (ControlMemory, op 3 | linear), then GetProcessInfo(type 20), then a stop
static void L0(Context* c) { c->r[0] = 0x10003; c->r[1] = c->r[2] = 0; c->r[3] = 0x1000; Svc(c, 0x01, 0x300004); }
static void L1(Context* c) { c->r[9] = c->r[1]; c->r[1] = 0xFFFF8001u; c->r[2] = 20; Svc(c, 0x2B, 0x300008); }
static void L2(Context* c) { c->r[10] = c->r[1]; c->r[11] = c->r[2]; Svc(c, 0x7E, 0x30000C); }

// kernels from 2.44 on (SMT IV: Apocalypse) put the linear heap at 0x30000000, and the game asks where it is
static void TestLinearHeap() {
    static const Entry entries[] = {{0x300000, L0}, {0x300004, L1}, {0x300008, L2}};
    for (uint32_t base : {kLinearVaddr, kNewLinearVaddr}) {
        auto rt = std::make_unique<Runtime>();
        g_rt = rt.get();
        rt->library.entries = entries;
        rt->library.count = 3;
        rt->linear_base = base;
        uint32_t pa = 0;
        CHECK(rt->mem.Allocate(Region::Application, 0x1000, true, &pa));
        rt->mem.Map(kStackTop - 0x1000, pa, 0x1000, true);
        rt->CreateThread("main", 0x300000, kStackTop, 0, 0x30);
        for (int i = 0; i < 3 && rt->RunFrame();) ++i;
        const Thread& t = *rt->threads[0];
        CHECK(rt->stop == "svc 0x7E is not implemented");
        CHECK(t.ctx.r[9] - base < kLinearSize && rt->mem.PhysicalOf(t.ctx.r[9]) == kFcramPaddr + (t.ctx.r[9] - base));
        CHECK(t.ctx.r[10] == uint32_t(kFcramPaddr - base) && t.ctx.r[11] == 0);
    }
}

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

    // a block inside a function is found through the function: the nearest entry below, in the same instruction set
    Library lib;
    static const Entry around[] = {{0x100000, B0}, {0x100101, B1}, {0x100200, B2}};
    lib.entries = around;
    lib.count = 3;
    CHECK(lib.Containing(0x100040) == B0 && lib.Containing(0x100180) == B0 && lib.Containing(0x100141) == B1);
    CHECK(lib.Containing(0x100300) == B2 && lib.Containing(0x120000) == nullptr && lib.Containing(0x0FFFFC) == nullptr);
    lib.no_resume.insert(0x100040);
    CHECK(lib.Containing(0x100040) == nullptr);
}

// -- hid:USER and fs:USER, driven through their IPC requests on a thread of their own --------------------------------

static const uint32_t kBuf = 0x00300000;  // a guest page for paths and data

// a runtime with one thread current and a page mapped at kBuf; requests go through Runtime::Request
static std::unique_ptr<Runtime> ServiceRuntime() {
    auto rt = std::make_unique<Runtime>();
    uint32_t pa = 0;
    CHECK(rt->mem.Allocate(Region::Application, 0x1000, false, &pa));
    rt->mem.Map(kBuf, pa, 0x1000, true);
    rt->CreateThread("main", 0x100000, kStackTop, 0, 0x30);
    rt->current = 0;
    return rt;
}
static uint32_t Word(Runtime& rt, uint32_t i) { return rt.mem.Read32(rt.threads[0]->tls + kIpcOffset + 4 * i); }
// sends `words` to the session behind `handle`; the reply's result
static uint32_t Send(Runtime& rt, uint32_t object, std::initializer_list<uint32_t> words) {
    uint32_t i = 0;
    for (uint32_t w : words) rt.mem.Write32(rt.threads[0]->tls + kIpcOffset + 4 * i++, w);
    rt.Request(rt.objects[object]);
    CHECK(rt.stop.empty());
    return Word(rt, 1);
}
static uint32_t Session(Runtime& rt, const char* name) { return rt.NewObject(Kind::Session, name); }
static uint32_t Put(Runtime& rt, const std::string& s, uint32_t at = 0) {  // a NUL-ended ASCII path at kBuf + at
    rt.mem.Write(kBuf + at, s.c_str(), uint32_t(s.size() + 1));
    return uint32_t(s.size() + 1);
}

static void TestInputScript() {
    std::vector<ScriptedInput> s;
    size_t bad = 0;
    CHECK(ParseInputScript("# title\n10 start\n12 A+B 3  # both\n\n20 touch 160 120 2\n30 circle 0 -1\n", &s, &bad));
    CHECK(s.size() == 4 && s[0].frame == 10 && s[0].frames == 5 && s[1].frames == 3);
    CHECK(ScriptedAt(s, 9).buttons == 0 && ScriptedAt(s, 10).buttons == kHidStart);
    CHECK(ScriptedAt(s, 13).buttons == (kHidStart | kHidA | kHidB) && ScriptedAt(s, 15).buttons == 0);
    const HidInput t = ScriptedAt(s, 21);
    CHECK(t.touch && t.touch_x == 160 && t.touch_y == 120 && !ScriptedAt(s, 22).touch);
    CHECK(ScriptedAt(s, 30).circle_y == -1.0f);
    s.clear();
    CHECK(!ParseInputScript("10 A\n11 JUMP\n", &s, &bad) && bad == 2);
    CHECK(!ParseInputScript("x A\n", &s, &bad) && bad == 1);
    CHECK(!ParseInputScript("5 touch 400 1\n", &s, &bad));
    CHECK(!ParseInputScript("5 A 0\n", &s, &bad));
}

static void TestHid() {
    auto rt = ServiceRuntime();
    const uint32_t hid = Session(*rt, "hid:USER");
    rt->HidUpdate();  // nothing to write before the title asks for the block
    CHECK(Send(*rt, hid, {IpcHeader(0x000A, 0, 0)}) == 0);
    CHECK(Word(*rt, 0) == IpcHeader(0x000A, 1, 7) && Word(*rt, 3) == rt->hid_handle && rt->hid_paddr);
    const uint8_t* b = rt->mem.HostOf(rt->hid_paddr);
    auto u32 = [&](uint32_t o) { uint32_t v; std::memcpy(&v, b + o, 4); return v; };
    auto s16 = [&](uint32_t o) { int16_t v; std::memcpy(&v, b + o, 2); return v; };

    rt->hid_input.buttons = kHidA;
    rt->hid_input.circle_x = 1.0f;
    rt->hid_input.touch = true;
    rt->hid_input.touch_x = 100;
    rt->hid_input.touch_y = 50;
    rt->HidUpdate();
    CHECK(u32(0x10) == 1 && u32(0x1C) == (kHidA | kHidCircleRight));  // index, held
    const uint32_t e1 = 0x28 + 1 * 0x10;
    CHECK(u32(e1) == (kHidA | kHidCircleRight) && u32(e1 + 4) == (kHidA | kHidCircleRight) && u32(e1 + 8) == 0);
    CHECK(s16(e1 + 12) == 150 && s16(e1 + 14) == 0);
    CHECK(u32(0xA8 + 0x10) == 1 && s16(0xA8 + 0x20 + 8) == 100 && s16(0xA8 + 0x20 + 10) == 50 && u32(0xA8 + 0x20 + 12) == 1);
    CHECK(rt->objects[rt->hid_events[0]].signaled && !rt->objects[rt->hid_events[2]].signaled);

    rt->hid_input = HidInput{};
    rt->hid_input.buttons = kHidB;
    rt->HidUpdate();
    const uint32_t e2 = 0x28 + 2 * 0x10;
    CHECK(u32(e2) == kHidB && u32(e2 + 4) == kHidB && u32(e2 + 8) == (kHidA | kHidCircleRight) && u32(0xA8 + 0x20 + 16 + 4) == 0);
    // the ring comes round after 8 samples: index 0, and the tick of that restart in the header
    rt->cycles = 0x123456789ull;
    for (int i = 0; i < 6; ++i) rt->HidUpdate();
    uint64_t tick;
    std::memcpy(&tick, b, 8);
    CHECK(u32(0x10) == 0 && tick == 0x123456789ull);

    // a sensor reports only while on: the accelerometer upright and still
    CHECK(Send(*rt, hid, {IpcHeader(0x0011, 0, 0)}) == 0);
    rt->HidUpdate();
    CHECK(u32(0x108 + 0x10) == 1 && s16(0x108 + 0x18 + 2) == -512 && s16(0x108 + 0x20 + 6 + 2) == -512);
    CHECK(rt->objects[rt->hid_events[2]].signaled && u32(0x158 + 0x10) == 0);
    CHECK(Send(*rt, hid, {IpcHeader(0x0015, 0, 0)}) == 0);
    float k;
    const uint32_t kb = Word(*rt, 2);
    std::memcpy(&k, &kb, 4);
    CHECK(k == 14.375f);
}

static void TestSaveArchive() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("prm_ctr_save_" + std::to_string(std::rand()));
    fs::remove_all(dir);
    auto rt = ServiceRuntime();
    rt->save_dir = dir.u8string();
    const uint32_t fsu = Session(*rt, "fs:USER");
    const uint32_t kEmpty = 1, kAscii = 3, kNotFormatted = 0xC8A04554, kFileNotFound = 0xC8804470;

    // a save never made: "not formatted", then formatted (512 blocks, 6 files) and opened
    CHECK(Send(*rt, fsu, {IpcHeader(0x080C, 3, 2), 4, kEmpty, 1, 0, kBuf}) == kNotFormatted);
    CHECK(Send(*rt, fsu, {IpcHeader(0x0845, 3, 2), 4, kEmpty, 1, 0, kBuf}) == kNotFormatted);
    CHECK(Send(*rt, fsu, {IpcHeader(0x084C, 9, 2), 4, kEmpty, 1, 512, 0, 6, 0, 0, 0, 0, kBuf}) == 0);
    CHECK(Send(*rt, fsu, {IpcHeader(0x0845, 3, 2), 4, kEmpty, 1, 0, kBuf}) == 0 && Word(*rt, 2) == 0x40000 && Word(*rt, 4) == 6);
    CHECK(Send(*rt, fsu, {IpcHeader(0x080C, 3, 2), 4, kEmpty, 1, 0, kBuf}) == 0);
    const uint32_t lo = Word(*rt, 2), hi = Word(*rt, 3);

    // a directory, a file in it, written past its end, the archive committed, closed
    uint32_t n = Put(*rt, "/dir");
    CHECK(Send(*rt, fsu, {IpcHeader(0x0809, 6, 2), 0, lo, hi, kAscii, n, 0, 0, kBuf}) == 0);
    CHECK(Send(*rt, fsu, {IpcHeader(0x0809, 6, 2), 0, lo, hi, kAscii, n, 0, 0, kBuf}) == 0xC82044B9);  // already there
    n = Put(*rt, "/dir/game1.sav");
    CHECK(Send(*rt, fsu, {IpcHeader(0x0808, 8, 2), 0, lo, hi, kAscii, n, 0, 4, 0, 0, kBuf}) == 0);
    CHECK(Send(*rt, fsu, {IpcHeader(0x0802, 7, 2), 0, lo, hi, kAscii, n, 3, 0, 0, kBuf}) == 0);
    const uint32_t file = uint32_t(rt->Resolve(Word(*rt, 3)));
    rt->mem.Write(kBuf + 0x100, "abcdef", 6);
    CHECK(Send(*rt, file, {IpcHeader(0x0803, 4, 2), 2, 0, 6, 1, 0, kBuf + 0x100}) == 0 && Word(*rt, 2) == 6);
    CHECK(Send(*rt, fsu, {IpcHeader(0x080D, 5, 4), lo, hi, 0, 0, 0, 0, 0, 0, 0}) == 0);  // commit
    CHECK(Send(*rt, file, {IpcHeader(0x0808, 0, 0)}) == 0);
    CHECK(fs::file_size(dir / "savedata" / "0000000000000000" / "dir" / "game1.sav") == 8);

    // opened again without "create" and read back whole
    CHECK(Send(*rt, fsu, {IpcHeader(0x0802, 7, 2), 0, lo, hi, kAscii, n, 1, 0, 0, kBuf}) == 0);
    const uint32_t again = uint32_t(rt->Resolve(Word(*rt, 3)));
    CHECK(Send(*rt, again, {IpcHeader(0x0804, 0, 0)}) == 0 && Word(*rt, 2) == 8);
    CHECK(Send(*rt, again, {IpcHeader(0x0802, 3, 2), 0, 0, 16, 0, kBuf + 0x200}) == 0 && Word(*rt, 2) == 8);
    char back[8];
    rt->mem.Read(kBuf + 0x200, back, 8);
    CHECK(std::memcmp(back, "\0\0abcdef", 8) == 0);

    // the directory lists it, by its UTF-16 and 8.3 names
    n = Put(*rt, "/dir");
    CHECK(Send(*rt, fsu, {IpcHeader(0x080B, 4, 2), lo, hi, kAscii, n, 0, kBuf}) == 0);
    const uint32_t listing = uint32_t(rt->Resolve(Word(*rt, 3)));
    CHECK(Send(*rt, listing, {IpcHeader(0x0801, 1, 2), 4, 0, kBuf + 0x400}) == 0 && Word(*rt, 2) == 1);
    CHECK(rt->mem.Read32(kBuf + 0x400) == ('g' | 'a' << 16) && rt->mem.ReadCString(kBuf + 0x400 + 0x20C, 9) == "GAME1");
    CHECK(rt->mem.Read32(kBuf + 0x400 + 0x220) == 8 && rt->mem.Read32(kBuf + 0x400 + 0x21C) >> 16 == 1);  // a file

    // deleted, then gone; a path out of the archive is refused
    n = Put(*rt, "/dir/game1.sav");
    CHECK(Send(*rt, fsu, {IpcHeader(0x0804, 5, 2), 0, lo, hi, kAscii, n, 0, kBuf}) == 0);
    CHECK(Send(*rt, fsu, {IpcHeader(0x0802, 7, 2), 0, lo, hi, kAscii, n, 1, 0, 0, kBuf}) == kFileNotFound);
    n = Put(*rt, "/../escape");
    CHECK(Send(*rt, fsu, {IpcHeader(0x0802, 7, 2), 0, lo, hi, kAscii, n, 7, 0, 0, kBuf}) == 0xE0E046BE);
    CHECK(!fs::exists(dir / "savedata" / "escape"));
    CHECK(Send(*rt, fsu, {IpcHeader(0x080E, 2, 0), lo, hi}) == 0);
    fs::remove_all(dir);
}

static void TestY2r() {
    Y2r s;  // BT.601 full range, 4:2:2 planes, RGBA8 in rows
    s.line_width = 8;
    s.lines = 2;
    std::vector<uint8_t> y(16, 128), u(8, 128), v(8, 128);
    y[1] = 255;
    std::vector<uint8_t> out = Y2rConvert(s, y, u, v);
    CHECK(out.size() == 8 * 2 * 4);
    CHECK(out[0] == 0xFF && out[1] == 128 && out[2] == 129 && out[3] == 128);  // alpha, blue, green, red: grey
    CHECK(out[4 + 1] == 255 && out[4 + 3] == 255);                              // white Y clamps to 255
    // RGB565 in 8x8 tiles: pixel (1, 1) is at Morton place 3 of the first tile
    s.output_format = 3;
    s.tiled = true;
    s.lines = 8;
    y.assign(64, 0);
    u.assign(32, 128);
    v.assign(32, 128);
    y[1 * 8 + 1] = 255;
    out = Y2rConvert(s, y, u, v);
    CHECK(out.size() == 64 * 2 && out[3 * 2] == 0xFF && out[3 * 2 + 1] == 0xFF && out[1 * 8 * 2 + 2] == 0);
    // YUYV: two pixels in four bytes
    s = Y2r();
    s.input_format = 4;
    s.output_format = 1;
    s.line_width = 8;
    s.lines = 1;
    std::vector<uint8_t> yuyv(16, 128);
    yuyv[2] = 0;  // the second pixel's Y
    out = Y2rConvert(s, yuyv, {}, {});
    CHECK(out.size() == 8 * 3 && out[2] == 128 && out[3 + 2] == 0);
}

int main() {
    TestMemory();
    TestIpc();
    TestRomFs();
    TestKernel();
    TestLinearHeap();
    TestInputScript();
    TestHid();
    TestSaveArchive();
    TestY2r();
    std::printf("unit_test_ctr_runtime: %d checks passed\n", g_checks);
    return 0;
}
