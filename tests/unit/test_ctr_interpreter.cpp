// Tests for src/ctr/runtime/interpreter: one class of instruction at a time, hand-assembled ARM, Thumb and VFP
// code on known registers and memory, then the hand-back to recompiled code in the runtime. No game data.
#undef NDEBUG
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

#include "ctr/runtime/interpreter.h"
#include "ctr/runtime/runtime.h"

using namespace personarm::ctr;

static int g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

// accesses no page has a pointer for: reads give a marker, writes are remembered
static uint32_t g_host_write = 0;
static uint8_t HR8(Context*, uint32_t) { return 0xEF; }
static uint16_t HR16(Context*, uint32_t) { return 0xBEEF; }
static uint32_t HR32(Context*, uint32_t) { return 0xDEADBEEF; }
static void HW8(Context*, uint32_t, uint8_t v) { g_host_write = v; }
static void HW16(Context*, uint32_t, uint16_t v) { g_host_write = v; }
static void HW32(Context*, uint32_t, uint32_t v) { g_host_write = v; }
static const Host kHost = {HR8, HR16, HR32, HW8, HW16, HW32, nullptr, nullptr};

static constexpr uint32_t kCode = 0x00100000, kData = 0x00200000;

// code at 0x100000, data at 0x200000 (sp starts at its 0x100), everything else through the host
struct Cpu {
    std::vector<uint8_t*> pages = std::vector<uint8_t*>(1u << 20);
    std::vector<uint8_t> code = std::vector<uint8_t>(0x1000), data = std::vector<uint8_t>(0x1000);
    uint32_t vfp[32] = {}, fpscr = 0;
    Context c{};
    std::string err;
    Cpu() {
        pages[kCode >> 12] = code.data();
        pages[kData >> 12] = data.data();
        c.read_pages = pages.data();
        c.write_pages = pages.data();
        c.vfp = vfp;
        c.fpscr = &fpscr;
        c.host = &kHost;
        c.r[13] = kData + 0x100;
        c.r[15] = kCode;
    }
    void Arm(std::initializer_list<uint32_t> ops) {
        uint32_t at = 0;
        for (uint32_t op : ops) { std::memcpy(&code[at], &op, 4); at += 4; }
        c.r[15] = kCode;
        c.thumb = 0;
    }
    void Thumb(std::initializer_list<uint16_t> ops) {
        uint32_t at = 0;
        for (uint16_t op : ops) { std::memcpy(&code[at], &op, 2); at += 2; }
        c.r[15] = kCode;
        c.thumb = 1;
    }
    void Run(int n) {
        for (int i = 0; i < n; ++i) {
            if (!InterpretOne(&c, &err)) { std::fprintf(stderr, "%s\n", err.c_str()); CHECK(false); }
        }
    }
    uint32_t Word(uint32_t a) const { uint32_t v; std::memcpy(&v, &data[a - kData], 4); return v; }
    void SetWord(uint32_t a, uint32_t v) { std::memcpy(&data[a - kData], &v, 4); }
    float S(int r) const { float f; std::memcpy(&f, &vfp[r], 4); return f; }
    void SetS(int r, float f) { std::memcpy(&vfp[r], &f, 4); }
    double D(int d) const { double v; uint32_t w[2] = {vfp[2 * d], vfp[2 * d + 1]}; std::memcpy(&v, w, 8); return v; }
};

static void TestDataProcessing() {
    Cpu x;
    x.Arm({0xE3A00102,    // mov r0, #0x80000000
           0xE0901000,    // adds r1, r0, r0
           0xE2512001,    // subs r2, r1, #1
           0xE1A03E22,    // mov r3, r2, lsr #28
           0x03A04001,    // moveq r4, #1 (not taken)
           0x13A04002,    // movne r4, #2
           0xE1A05313,    // mov r5, r3, lsl r3
           0xE28F6000,    // add r6, pc, #0
           0xE1B08063});  // movs r8, r3, rrx
    Context& c = x.c;
    x.Run(2);
    CHECK(c.r[1] == 0 && c.z && c.c && c.v && !c.n);
    x.Run(1);
    CHECK(c.r[2] == 0xFFFFFFFF && c.n && !c.z && !c.c && !c.v);
    x.Run(6);
    CHECK(c.r[3] == 0xF && c.r[4] == 2 && c.r[5] == 0x78000 && c.r[6] == kCode + 0x1C + 8);
    CHECK(c.r[8] == 7 && c.c && !c.n);  // the old carry (clear) shifted in, bit 0 out
    CHECK(c.r[15] == kCode + 9 * 4);
}

static void TestMultiply() {
    Cpu x;
    Context& c = x.c;
    c.r[0] = 0xFFFFFFFE;  // -2
    c.r[1] = 3;
    c.r[7] = 1;
    c.r[8] = 2;
    c.r[10] = 10;
    c.r[12] = 0x7FFFFFFF;
    x.Arm({0xE0020190,    // mul r2, r0, r1
           0xE0C43190,    // smull r3, r4, r0, r1
           0xE0865190,    // umull r5, r6, r0, r1
           0xE0487190,    // umaal r7, r8, r0, r1
           0xE109A180,    // smlabb r9, r0, r1, r10
           0xE10CB05C});  // qadd r11, r12, r12
    x.Run(6);
    CHECK(c.r[2] == 0xFFFFFFFA);
    CHECK(c.r[3] == 0xFFFFFFFA && c.r[4] == 0xFFFFFFFF);
    CHECK(c.r[5] == 0xFFFFFFFA && c.r[6] == 2);
    CHECK(c.r[7] == 0xFFFFFFFD && c.r[8] == 2);
    CHECK(c.r[9] == 4);
    CHECK(c.r[11] == 0x7FFFFFFF && c.q);
}

static void TestLoadStore() {
    Cpu x;
    Context& c = x.c;
    c.r[0] = kData;
    c.r[1] = 0x1234ABCD;
    c.r[4] = 0x11111111;
    c.r[5] = 0x22222222;
    c.r[14] = 0x0BADF00D;
    x.Arm({0xE5A01004,    // str r1, [r0, #4]!
           0xE4D02001,    // ldrb r2, [r0], #1
           0xE15030F1,    // ldrsh r3, [r0, #-1]
           0xE1C040F3,    // strd r4, r5, [r0, #3]
           0xE1C060D3,    // ldrd r6, r7, [r0, #3]
           0xE92D4006,    // push {r1, r2, lr}
           0xE8BD0700});  // pop {r8, r9, r10}
    x.Run(1);
    CHECK(c.r[0] == kData + 4 && x.Word(kData + 4) == 0x1234ABCD);
    x.Run(2);
    CHECK(c.r[2] == 0xCD && c.r[0] == kData + 5 && c.r[3] == 0xFFFFABCD);
    x.Run(2);
    CHECK(x.Word(kData + 8) == 0x11111111 && x.Word(kData + 12) == 0x22222222 && c.r[6] == 0x11111111 && c.r[7] == 0x22222222);
    x.Run(1);
    CHECK(c.r[13] == kData + 0x100 - 12 && x.Word(kData + 0x100 - 4) == 0x0BADF00D);
    x.Run(1);
    CHECK(c.r[13] == kData + 0x100 && c.r[8] == 0x1234ABCD && c.r[9] == 0xCD && c.r[10] == 0x0BADF00D);

    // a page without a pointer goes through the host
    Cpu y;
    y.c.r[1] = 0x00300000;
    y.c.r[2] = 0x55;
    y.Arm({0xE5910000,    // ldr r0, [r1]
           0xE5C12000});  // strb r2, [r1]
    y.Run(2);
    CHECK(y.c.r[0] == 0xDEADBEEF && g_host_write == 0x55);
}

static void TestExclusive() {
    Cpu x;
    Context& c = x.c;
    c.r[0] = kData;
    c.r[3] = 0xAAAA5555;
    c.r[5] = 0x77;
    x.SetWord(kData, 42);
    x.Arm({0xE1901F9F,    // ldrex r1, [r0]
           0xE1802F93,    // strex r2, r3, [r0]
           0xE1802F93,    // strex r2, r3, [r0]: the monitor is clear now
           0xE1004095,    // swp r4, r5, [r0]
           0xE1901F9F,    // ldrex r1, [r0]
           0xF57FF01F,    // clrex
           0xE1802F93});  // strex r2, r3, [r0]
    x.Run(2);
    CHECK(c.r[1] == 42 && c.r[2] == 0 && x.Word(kData) == 0xAAAA5555 && !c.exclusive);
    x.Run(1);
    CHECK(c.r[2] == 1);
    x.Run(1);
    CHECK(c.r[4] == 0xAAAA5555 && x.Word(kData) == 0x77);
    x.Run(1);
    CHECK(c.exclusive && c.exclusive_address == kData);
    x.Run(2);
    CHECK(c.r[2] == 1 && x.Word(kData) == 0x77);
}

static void TestBranches() {
    Cpu x;
    Context& c = x.c;
    x.Arm({0xEB000002});  // bl +8
    x.Run(1);
    CHECK(c.r[15] == kCode + 0x10 && c.r[14] == kCode + 4);
    c.r[0] = kCode + 0x21;
    x.Arm({0xE12FFF10});  // bx r0
    x.Run(1);
    CHECK(c.thumb && c.r[15] == kCode + 0x20);
    x.Arm({0xFB000000});  // blx +2 to Thumb
    x.Run(1);
    CHECK(c.thumb && c.r[15] == kCode + 0xA && c.r[14] == kCode + 4);
    c.r[1] = kData;
    x.SetWord(kData, kCode + 0x41);
    x.Arm({0xE591F000});  // ldr pc, [r1]
    x.Run(1);
    CHECK(c.thumb && c.r[15] == kCode + 0x40);
    x.Arm({0x0A000003});  // beq, not taken
    c.z = 0;
    x.Run(1);
    CHECK(c.r[15] == kCode + 4);

    x.Arm({0xEF000032});  // svc 0x32
    x.Run(1);
    CHECK(c.exit == EXIT_SVC && c.svc == 0x32 && c.r[15] == kCode + 4);
    c.exit = EXIT_NONE;

    c.tls = 0x1FF82000;
    x.Arm({0xEE1D0F70, 0xEE070F9A});  // mrc p15, 0, r0, c13, c0, 3 (the TLS address); mcr p15 c7 (a barrier)
    x.Run(2);
    CHECK(c.r[0] == 0x1FF82000);

    c.r[2] = 0x12345678;
    c.r[3] = 0x80000000;
    c.n = c.z = c.c = c.v = 0;
    x.Arm({0xE128F003,    // msr cpsr_f, r3
           0xE10F4000});  // mrs r4, cpsr
    x.Run(2);
    CHECK(c.n && !c.z && c.r[4] == 0x8000001F);
}

static void TestMedia() {
    Cpu x;
    Context& c = x.c;
    c.r[0] = 0x80FF0102;
    c.r[1] = 0x80010304;
    c.r[6] = 300;
    c.r[8] = 0xFFFFFFFB;
    x.Arm({0xE6502F91,    // uadd8 r2, r0, r1
           0xE6803FB1,    // sel r3, r0, r1
           0xE6204F11,    // qadd16 r4, r0, r1
           0xE6A75016,    // ssat r5, #8, r6
           0xE6E87018,    // usat r7, #8, r8
           0xE6CF9070,    // uxtb16 r9, r0
           0xE6B1A070,    // sxtah r10, r1, r0
           0xE6BFBF30,    // rev r11, r0
           0xE6BFCFB0}); // rev16 r12, r0
    x.Run(1);
    CHECK(c.r[2] == 0x00000406 && c.ge == 0xC);
    x.Run(1);
    CHECK(c.r[3] == 0x80FF0304);
    x.Run(1);
    CHECK(c.r[4] == 0x80000406 && c.ge == 0xC);
    x.Run(2);
    CHECK(c.r[5] == 127 && c.q && c.r[7] == 0);
    x.Run(4);
    CHECK(c.r[9] == 0x00FF0002 && c.r[10] == 0x80010406 && c.r[11] == 0x0201FF80 && c.r[12] == 0xFF800201);

    x.Arm({0xE6802811,    // pkhbt r2, r0, r1, lsl #16
           0xE703F110,    // smuad r3, r0, r1
           0xE754F110,    // smmul r4, r0, r1
           0xE785F110,    // usad8 r5, r0, r1
           0xE16F6F11});  // clz r6, r1
    x.Run(5);
    CHECK(c.r[2] == 0x03040102);
    CHECK(c.r[3] == uint32_t(0x0102 * 0x0304 + int32_t(int16_t(0x80FF)) * int16_t(0x8001)));
    CHECK(c.r[4] == uint32_t((int64_t(int32_t(0x80FF0102)) * int32_t(0x80010304)) >> 32));
    CHECK(c.r[5] == 258 && c.r[6] == 0);
}

static void TestVfp() {
    Cpu x;
    Context& c = x.c;
    x.SetS(0, 1.5f);
    x.SetS(1, 2.0f);
    c.r[1] = kData;
    x.Arm({0xEE301A20,    // vadd.f32 s2, s0, s1
           0xEE611A20,    // vmul.f32 s3, s2, s1
           0xEEB72AE1,    // vcvt.f64.f32 d2, s3
           0xEEB40A60,    // vcmp.f32 s0, s1
           0xEEF1FA10,    // vmrs APSR_nzcv, fpscr
           0xEEBD2AE1,    // vcvt.s32.f32 s4, s3
           0xEEF82AC2,    // vcvt.f32.s32 s5, s4
           0xEE120A90,    // vmov r0, s5
           0xEDC12A01,    // vstr s5, [r1, #4]
           0xED2D0B04,    // vpush {d0, d1}
           0xECBD6B04}); // vpop {d6, d7}
    x.Run(3);
    CHECK(x.S(2) == 3.5f && x.S(3) == 7.0f && x.D(2) == 7.0);
    x.Run(2);
    CHECK(x.fpscr == 0x80000000u && c.n && !c.z && !c.c);
    x.Run(3);
    CHECK(x.vfp[4] == 7 && x.S(5) == 7.0f && c.r[0] == 0x40E00000);
    x.Run(1);
    CHECK(x.Word(kData + 4) == 0x40E00000);
    const uint32_t d0 = x.vfp[0], d1 = x.vfp[3];
    x.Run(2);
    CHECK(c.r[13] == kData + 0x100 && x.vfp[12] == d0 && x.vfp[15] == d1);

    // flush-to-zero on results, from fpscr
    x.SetS(9, 1e-20f);
    x.Arm({0xEE244AA4});  // vmul.f32 s8, s9, s9
    x.Run(1);
    CHECK(x.S(8) != 0.0f);
    x.fpscr = 1u << 24;
    x.Arm({0xEE244AA4});
    x.Run(1);
    CHECK(x.vfp[8] == 0);

    // a short vector of two: s8, s9 = s16 + s24, s17 + s25
    x.fpscr = 1u << 16;
    x.SetS(16, 1.0f); x.SetS(17, 2.0f); x.SetS(24, 10.0f); x.SetS(25, 20.0f);
    x.Arm({0xEE384A0C});  // vadd.f32 s8, s16, s24
    x.Run(1);
    CHECK(x.S(8) == 11.0f && x.S(9) == 22.0f);
    x.fpscr = 0;

    // doubles through two core registers, and a square root
    const double sixteen = 16.0;
    uint32_t w[2];
    std::memcpy(w, &sixteen, 8);
    c.r[2] = w[0];
    c.r[3] = w[1];
    x.Arm({0xEC432B10,    // vmov d0, r2, r3
           0xEEB11BC0,    // vsqrt.f64 d1, d0
           0xEC554B11,    // vmov r4, r5, d1
           0xEEE12A10});  // vmsr fpscr, r2
    x.Run(3);
    const double four = 4.0;
    std::memcpy(w, &four, 8);
    CHECK(x.D(1) == 4.0 && c.r[4] == w[0] && c.r[5] == w[1]);
    c.r[2] = 0x00C00000;  // round toward zero
    x.Run(1);
    CHECK(x.fpscr == 0x00C00000);
}

static void TestThumb() {
    Cpu x;
    Context& c = x.c;
    x.Thumb({0x2005,    // movs r0, #5
             0x0081,    // lsls r1, r0, #2
             0x3915,    // subs r1, #21
             0x1803,    // adds r3, r0, r0
             0x4343,    // muls r3, r0
             0x4698,    // mov r8, r3
             0x4480,    // add r8, r0
             0xB501,    // push {r0, lr}
             0xBC30,    // pop {r4, r5}
             0x4E03,    // ldr r6, [pc, #12]
             0xBA07,    // rev r7, r0
             0x9301,    // str r3, [sp, #4]
             0x9A01,    // ldr r2, [sp, #4]
             0xB2C9,    // uxtb r1, r1
             0x0000, 0x0000,
             0xCAFE, 0x1234});  // the literal ldr r6 reads, at 0x100020
    c.r[14] = 0x0DDBA11;
    x.Run(2);
    CHECK(c.r[0] == 5 && c.r[1] == 20);
    x.Run(1);
    CHECK(c.r[1] == 0xFFFFFFFF && c.n && !c.c);
    x.Run(4);
    CHECK(c.r[3] == 50 && c.r[8] == 55);
    x.Run(2);
    CHECK(c.r[4] == 5 && c.r[5] == 0x0DDBA11 && c.r[13] == kData + 0x100);
    x.Run(1);
    CHECK(c.r[6] == 0x1234CAFE);
    x.Run(4);
    CHECK(c.r[7] == 0x05000000 && c.r[2] == 50 && c.r[1] == 0xFF && c.r[15] == kCode + 28);

    // bl, blx to ARM, bx to ARM, pop pc, b, svc
    x.Thumb({0xF000, 0xF806});  // bl +0x0C
    x.Run(2);
    CHECK(c.thumb && c.r[15] == kCode + 0x10 && c.r[14] == kCode + 5);
    x.Thumb({0xF000, 0xE806});  // blx to ARM
    x.Run(2);
    CHECK(!c.thumb && c.r[15] == kCode + 0x10 && c.r[14] == kCode + 5);
    c.r[14] = kCode + 0x40;
    x.Thumb({0x4770});  // bx lr
    x.Run(1);
    CHECK(!c.thumb && c.r[15] == kCode + 0x40);
    x.SetWord(kData + 0x100, kCode + 0x21);
    x.Thumb({0xBD00});  // pop {pc}
    x.Run(1);
    CHECK(c.thumb && c.r[15] == kCode + 0x20 && c.r[13] == kData + 0x104);
    x.Thumb({0xE7FE});  // b .
    x.Run(1);
    CHECK(c.r[15] == kCode);
    c.z = 1;
    x.Thumb({0xD001});  // beq +2
    x.Run(1);
    CHECK(c.r[15] == kCode + 6);
    x.Thumb({0xDF2D});  // svc 0x2D
    x.Run(1);
    CHECK(c.exit == EXIT_SVC && c.svc == 0x2D && c.r[15] == kCode + 2);
}

static void TestRefusals() {
    Cpu x;
    x.Arm({0xE7F000F0});  // udf
    CHECK(!InterpretOne(&x.c, &x.err) && x.c.r[15] == kCode);
    CHECK(x.err.find("0xE7F000F0") != std::string::npos && x.err.find("0x00100000") != std::string::npos);
    x.Arm({0xE1200070});  // bkpt
    CHECK(!InterpretOne(&x.c, &x.err) && x.err.find("breakpoint") == 0);
    x.Thumb({0xBE00});  // bkpt
    CHECK(!InterpretOne(&x.c, &x.err) && x.err.find("0xBE00") != std::string::npos && x.err.find("Thumb") != std::string::npos);
    x.c.r[15] = 0x00400000;
    CHECK(!InterpretOne(&x.c, &x.err) && x.err.find("branch to unmapped 0x00400000") == 0);
}

// -- the runtime: interpreted code runs until r15 reaches an address the library has --------------------------------

static Runtime* g_rt;
static uint32_t g_seen = 0, g_after = 0;
static uint64_t g_interpreted = 0;
static void Known(Context* c) {
    g_seen = c->r[4];
    g_interpreted = g_rt->interpreted;
    c->host->interpret(c, 0x0030000C, 0xE2844002);  // what recomp.h's INTERPRET does
    g_after = c->r[4];
    c->svc = 0x7E;  // an svc nobody implemented ends the run
    c->exit = EXIT_SVC;
    c->r[15] = 0x00300014;
    c->budget -= 3;
}

static void TestHandBack() {
    static const Entry entries[] = {{0x00300008, Known}};
    auto rt = std::make_unique<Runtime>();
    g_rt = rt.get();
    rt->library.entries = entries;
    rt->library.count = 1;
    uint32_t pa = 0;
    CHECK(rt->mem.Allocate(Region::Application, 0x2000, true, &pa));
    rt->mem.Map(0x00300000, pa, 0x1000, false);
    rt->mem.Map(kStackTop - 0x1000, pa + 0x1000, 0x1000, true);
    const uint32_t code[] = {0xE3A04007,   // mov r4, #7
                             0xE2844001,   // add r4, r4, #1
                             0xE1A00000,   // (recompiled) nop
                             0xE2844002};  // add r4, r4, #2, handed to the interpreter
    rt->mem.Write(0x00300000, code, sizeof code, true);
    rt->CreateThread("main", 0x00300000, kStackTop, 0, 0x30);
    for (int i = 0; i < 3 && rt->RunFrame();) ++i;
    CHECK(g_seen == 8 && g_interpreted == 2);  // two instructions interpreted, then the library's code
    CHECK(g_after == 10 && rt->interpreted == 3);
    CHECK(rt->stop == "svc 0x7E is not implemented");
}

// A recompiled loop whose one block is longer than many slices.
static uint32_t g_blocks = 0;
static void LongBlock(Context* c) {
    for (;; ++g_blocks) {
        if (c->budget < 60000) {
            c->r[15] = 0x00300000;
            c->exit = EXIT_BUDGET;
            return;
        }
        c->budget -= 60000;
    }
}

// Such a block waits for the next slice or runs over this one; the interpreter never gets it.
static void TestLongBlock() {
    static const Entry entries[] = {{0x00300000, LongBlock}};
    auto rt = std::make_unique<Runtime>();
    rt->library.entries = entries;
    rt->library.count = 1;
    uint32_t pa = 0;
    CHECK(rt->mem.Allocate(Region::Application, 0x2000, true, &pa));
    rt->mem.Map(0x00300000, pa, 0x1000, false);
    rt->mem.Map(kStackTop - 0x1000, pa + 0x1000, 0x1000, true);
    const uint32_t loop = 0xEAFFFFFE;  // b .
    rt->mem.Write(0x00300000, &loop, sizeof loop, true);
    rt->CreateThread("main", 0x00300000, kStackTop, 0, 0x30);
    for (int i = 0; i < 120 && rt->RunFrame();) ++i;
    CHECK(rt->stop.empty() && g_blocks > 5000);
    CHECK(rt->interpreted == 0);
}

int main() {
    TestDataProcessing();
    TestMultiply();
    TestLoadStore();
    TestExclusive();
    TestBranches();
    TestMedia();
    TestVfp();
    TestThumb();
    TestRefusals();
    TestHandBack();
    TestLongBlock();
    std::printf("unit_test_ctr_interpreter: %d checks passed\n", g_checks);
    return 0;
}
