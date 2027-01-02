// Tests for src/ctr/state.h, the Native runtime's save states: the reader/writer, then each component written, read
// into a fresh one and written again (the same bytes), and a whole runtime running a tiny program of host functions:
// loaded from a state it goes on exactly as the one that saved, and states of another game, another version or a
// damaged file are refused with the runtime untouched. No game data.
#undef NDEBUG
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "ctr/gpu/pica.h"
#include "ctr/runtime/runtime.h"
#include "ctr/state.h"

using namespace personarm::ctr;

static int g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

template <typename T> static std::vector<uint8_t> Bytes(T& v) {
    std::vector<uint8_t> out;
    StateIo io(&out);
    io(v);
    return out;
}
template <typename T> static bool Read(const std::vector<uint8_t>& bytes, T& v) {
    StateIo io(bytes.data(), bytes.size());
    io(v);
    return io.Ok() && io.Left() == 0;
}

struct Sample {
    std::string name;
    std::vector<int32_t> numbers;
    std::map<uint32_t, std::string> names;
    std::vector<std::pair<uint32_t, uint32_t>> pairs;
    std::vector<uint8_t> pipes[2];
    std::unique_ptr<std::string> owned;
    std::shared_ptr<std::vector<uint8_t>> shared, none;
    uint64_t plain[3] = {};
};
static void Serialize(StateIo& io, Sample& s) { io.All(s.name, s.numbers, s.names, s.pairs, s.pipes, s.owned, s.shared, s.none, s.plain); }

static void TestIo() {
    Sample a;
    a.name = "thread1";
    a.numbers = {1, -2, 3};
    a.names = {{7, "fs:USER"}, {9, ""}};
    a.pairs = {{1, 2}, {3, 4}};
    a.pipes[1] = {5, 6};
    a.owned = std::make_unique<std::string>("x");
    a.shared = std::make_shared<std::vector<uint8_t>>(3, uint8_t(8));
    a.plain[2] = 0x123456789ull;
    const std::vector<uint8_t> bytes = Bytes(a);
    Sample b;
    b.none = std::make_shared<std::vector<uint8_t>>();  // replaced by the null it was
    CHECK(Read(bytes, b));
    CHECK(b.name == a.name && b.numbers == a.numbers && b.names == a.names && b.pairs == a.pairs && b.pipes[0].empty() && b.pipes[1] == a.pipes[1]);
    CHECK(b.owned && *b.owned == "x" && b.shared && *b.shared == *a.shared && !b.none && b.plain[2] == a.plain[2]);
    CHECK(Bytes(b) == bytes);
    // cut short: zeros and a failure, never a read past the end or a huge allocation
    Sample c;
    CHECK(!Read(std::vector<uint8_t>(bytes.begin(), bytes.begin() + 20), c));
    std::vector<uint8_t> huge(8, 0xFF);  // a string 2^64 - 1 bytes long
    std::string s;
    CHECK(!Read(huge, s) && s.empty());

    // host paths under the root are kept relative to it, so a state follows its folder
    std::string in = "D:/run1/save/user/sdmc/file", out = "D:/elsewhere/x";
    std::vector<uint8_t> paths;
    StateIo w(&paths);
    w.root = "D:/run1/save";
    w.Path(in);
    w.Path(out);
    StateIo r(paths.data(), paths.size());
    r.root = "E:/moved";
    std::string p1, p2;
    r.Path(p1);
    r.Path(p2);
    CHECK(p1 == "E:/moved/user/sdmc/file" && p2 == "D:/elsewhere/x");
}

static void TestMemory() {
    auto m = std::make_unique<Memory>();
    uint32_t a = 0, b = 0;
    CHECK(m->Allocate(Region::Application, 0x2000, false, &a) && m->Allocate(Region::Base, 0x1000, false, &b));
    m->Map(0x00100000, a, 0x2000, true);
    m->Map(0x00200000, b, 0x1000, false);
    m->Map(kVramVaddr, kVramPaddr, kVramSize, true);
    m->Write32(0x00100FFC, 0xA1B2C3D4);
    m->Write32(0x00200010, 7);
    m->Write32(kVramVaddr + 0x1000, 9);
    std::vector<uint8_t> bytes;
    StateIo w(&bytes);
    m->Serialize(w);
    CHECK(bytes.size() < 64 * 1024 + 9 * 0x1000);  // three pages that are not zeros, not 140 MiB
    auto n = std::make_unique<Memory>();
    n->Map(0x00300000, a, 0x1000, true);  // a mapping the state does not have goes
    n->Write32(0x00300000, 5);
    StateIo r(bytes.data(), bytes.size());
    n->Serialize(r);
    CHECK(r.Ok() && r.Left() == 0);
    CHECK(n->Read32(0x00100FFC) == 0xA1B2C3D4 && n->Read32(0x00200010) == 7 && n->Read32(kVramVaddr + 0x1000) == 9);
    CHECK(n->Read32(0x00300000) == 0 && !n->IsMapped(0x00300000) && n->HostOf(a)[0] == 0);
    CHECK(n->PhysicalOf(0x00101004) == a + 0x1004 && n->write_pages()[0x200] == nullptr && n->read_pages()[0x200] == n->HostOf(b));
    CHECK(n->RegionUsed(Region::Application) == 0x2000 && n->RegionUsed(Region::Base) == 0x1000);
    std::vector<uint8_t> again;
    StateIo w2(&again);
    n->Serialize(w2);
    CHECK(again == bytes);
}

static void TestPica() {
    std::vector<uint8_t> vram(0x1000);
    gpu::Pica p([&](uint32_t, uint32_t) { return vram.data(); });
    p.WriteRegister(0x100, 0x12345678);
    p.regs[0x2C0] = 3;
    p.vs.code[5] = 0xDEADBEEF;
    p.vs.f[95][3] = 1.5f;
    p.stats.draws = 42;
    std::vector<uint8_t> bytes;
    StateIo w(&bytes);
    p.Serialize(w);
    gpu::Pica q([&](uint32_t, uint32_t) { return vram.data(); });
    q.state_dirty = false;
    const uint64_t version = q.light_tables().version;
    StateIo r(bytes.data(), bytes.size());
    q.Serialize(r);
    CHECK(r.Ok() && r.Left() == 0);
    CHECK(q.regs[0x100] == 0x12345678 && q.regs[0x2C0] == 3 && q.vs.code[5] == 0xDEADBEEF && q.vs.f[95][3] == 1.5f && q.stats.draws == 42);
    CHECK(q.state_dirty && q.light_tables().version == version + 1);  // a host GPU takes everything anew
}

// -- a whole runtime: two threads, an event and a mutex, sleeping and waking each other ----------------------------

static const uint32_t kBuf = 0x00300000;
static Runtime* Rt(Context* c) { return static_cast<Runtime*>(c->user); }
static void Svc(Context* c, uint32_t n, uint32_t next) { c->svc = n; c->exit = EXIT_SVC; c->r[15] = next; c->budget -= 4; }
// main, 0x100000: CreateEvent, CreateMutex(locked), then a loop: count, signal the event, sleep 1 ms
static void M0(Context* c) { c->r[1] = 0; Svc(c, 0x17, 0x100004); }
static void M1(Context* c) { c->r[5] = c->r[1]; c->r[1] = 1; Svc(c, 0x13, 0x100008); }
static void M2(Context* c) { c->r[6] = c->r[1]; c->r[0] = 1000000; c->r[1] = 0; Svc(c, 0x0A, 0x10000C); }
static void M3(Context* c) { Rt(c)->mem.Write32(kBuf, ++c->r[4]); c->r[0] = c->r[5]; Svc(c, 0x18, 0x100010); }
static void M4(Context* c) { c->r[0] = 1000000; c->r[1] = 0; Svc(c, 0x0A, 0x10000C); }
// thread1, 0x200000: waits on the event (the first handle), counts, waits again
static void T0(Context* c) { c->r[0] = 0x10000; c->r[2] = c->r[3] = ~0u; Svc(c, 0x24, 0x200004); }
static void T1(Context* c) { Rt(c)->mem.Write32(kBuf + 4, ++c->r[7]); c->r[0] = 0x10000; c->r[2] = c->r[3] = ~0u; Svc(c, 0x24, 0x200004); }
static const Entry kEntries[] = {{0x100000, M0}, {0x100004, M1}, {0x100008, M2}, {0x10000C, M3}, {0x100010, M4}, {0x200000, T0}, {0x200004, T1}};

static std::unique_ptr<Runtime> Fresh() {
    auto rt = std::make_unique<Runtime>();
    rt->library.entries = kEntries;
    rt->library.count = sizeof kEntries / sizeof kEntries[0];
    rt->title_id = 0x00040000000AE000ull;
    rt->code_hash = 0x1234;
    return rt;
}

static void TestRuntime() {
    auto rt = Fresh();
    uint32_t pa = 0;
    CHECK(rt->mem.Allocate(Region::Application, 0x1000, false, &pa));
    rt->mem.Map(kBuf, pa, 0x1000, true);
    rt->CreateThread("main", 0x100000, kStackTop, 0, 0x30);
    rt->CreateThread("thread1", 0x200000, kStackTop - 0x800, 0, 0x31);
    for (int i = 0; i < 5; ++i) CHECK(rt->RunFrame());
    CHECK(rt->mem.Read32(kBuf) > 50 && rt->mem.Read32(kBuf + 4) > 50 && rt->objects.size() >= 2);
    const std::vector<uint8_t> state = SaveState(*rt);

    // loaded into a fresh runtime: the same state, and the next frames run the same
    auto copy = Fresh();
    std::string err;
    CHECK(LoadState(*copy, state, &err));
    CHECK(SaveState(*copy) == state);
    CHECK(copy->threads[1]->ctx.vfp == copy->threads[1]->vfp && copy->threads[0]->ctx.user == copy.get());
    for (int i = 0; i < 5; ++i) CHECK(rt->RunFrame() && copy->RunFrame());
    CHECK(SaveState(*copy) == SaveState(*rt));
    CHECK(copy->frames == 10 && copy->mem.Read32(kBuf) == rt->mem.Read32(kBuf));

    // and back to the earlier moment in the runtime that saved it
    CHECK(LoadState(*rt, state, &err) && rt->frames == 5 && SaveState(*rt) == state);

    // the save data it has open, into a folder without one: made again, so the title can save there
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("prm_ctr_state_" + std::to_string(std::rand()));
    fs::remove_all(dir);
    auto saver = Fresh(), loader = Fresh();
    saver->save_dir = (dir / "a").u8string();
    saver->archives[1] = {4, saver->save_dir + "/savedata/x"};
    loader->save_dir = (dir / "b").u8string();
    CHECK(LoadState(*loader, SaveState(*saver), &err) && fs::is_directory(dir / "b" / "savedata" / "x") && !fs::exists(dir / "a"));
    fs::remove_all(dir);

    // refused, the runtime untouched: another game, another version of it, another format, damaged, cut short
    const std::vector<uint8_t> now = SaveState(*copy);
    auto refused = [&](std::vector<uint8_t> s, const char* why) {
        std::string e;
        const bool loaded = LoadState(*copy, s, &e);
        return !loaded && e.find(why) != std::string::npos && SaveState(*copy) == now;
    };
    auto other = Fresh();
    other->title_id = 0x0004000000123400ull;
    CHECK(!LoadState(*other, state, &err) && err.find("of another game") == 0);
    other = Fresh();
    other->code_hash = 0x5678;
    CHECK(!LoadState(*other, state, &err) && err == "of another version of this game");
    std::vector<uint8_t> s = state;
    s[8] = 99;  // the format's version
    CHECK(refused(s, "another version of PersonaRM"));
    s = state;
    s[s.size() / 2] ^= 1;
    CHECK(refused(s, "damaged"));
    CHECK(refused(std::vector<uint8_t>(state.begin(), state.end() - 1), "damaged"));
    CHECK(refused(std::vector<uint8_t>(state.begin(), state.begin() + 10), "not a save state"));

    // through a file
    const std::string path = "unit_test_ctr_state.state";
    CHECK(SaveStateFile(*rt, path, &err));
    auto from_file = Fresh();
    CHECK(LoadStateFile(*from_file, path, &err) && SaveState(*from_file) == state);
    std::remove(path.c_str());
    CHECK(!LoadStateFile(*from_file, path, &err) && err.find("cannot read") == 0);
}

int main() {
    TestIo();
    TestMemory();
    TestPica();
    TestRuntime();
    std::printf("unit_test_ctr_state: %d checks passed\n", g_checks);
    return 0;
}
