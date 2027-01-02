// Tests for src/ctr/gpu: texel and pixel formats, the command-list decoder, the vertex shader interpreter, and one
// draw (and a textured one on several threads) and one display transfer end to end, on a few KiB of fake guest memory. No game data.
#undef NDEBUG
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "ctr/gpu/pica.h"

using namespace personarm::ctr::gpu;

static int g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

constexpr uint32_t kBase = 0x20000000;  // the fake memory's physical address
static std::vector<uint8_t> g_mem(0x10000);
static uint8_t* HostOf(uint32_t pa, uint32_t size) {
    return pa >= kBase && pa - kBase + uint64_t(size) <= g_mem.size() ? &g_mem[pa - kBase] : nullptr;
}

static uint32_t ToF24(float f) {
    uint32_t b;
    std::memcpy(&b, &f, 4);
    const uint32_t sign = b >> 31, e = b >> 23 & 0xFF;
    return e == 0 ? sign << 23 : sign << 23 | (e - 64) << 16 | (b & 0x7FFFFF) >> 7;
}

static void TestFormats() {
    CHECK(F24(0x3F0000) == 1.0f && F24(0xC00000) == -2.0f && F24(0) == 0.0f && F24(ToF24(0.375f)) == 0.375f);
    uint8_t p[4];
    EncodeColor(Color::RGB565, 0xFF00FF00, p);  // green
    CHECK(p[0] == 0xE0 && p[1] == 0x07 && DecodeColor(Color::RGB565, p) == 0xFF00FF00);
    EncodeColor(Color::RGBA8, 0x80332211, p);
    CHECK(p[0] == 0x80 && p[1] == 0x33 && p[3] == 0x11 && DecodeColor(Color::RGBA8, p) == 0x80332211);
    EncodeColor(Color::RGB5A1, 0xFFFFFFFF, p);
    CHECK(p[0] == 0xFF && p[1] == 0xFF);
    const uint8_t rgba4[2] = {0x2F, 0x8A};
    CHECK(DecodeColor(Color::RGBA4, rgba4) == 0xFF22AA88u);  // r 8, g A, b 2, a F
    CHECK(ScreenFormat(2) == Color::RGB565 && BufferFormat(2) == Color::RGB5A1 && BytesPerPixel(Color::RGB8) == 3);
    // 8x8 tiles in Morton order: (3, 5) is texel 39, the second tile starts at 64
    CHECK(TiledOffset(3, 5, 16, 4) == 39 * 4 && TiledOffset(8, 0, 16, 1) == 64 && TiledOffset(0, 8, 16, 1) == 128);

    std::vector<uint8_t> t(8 * 8 * 4);
    const uint8_t abgr[4] = {0x40, 0x30, 0x20, 0x10};
    std::memcpy(&t[39 * 4], abgr, 4);
    CHECK(DecodeTexel(RGBA8, t.data(), 8, 3, 5) == 0x40302010u);
    t.assign(64, 0);
    t[39 / 2] = 0x9C;  // texel 39 odd: the high nibble
    CHECK(DecodeTexel(I4, t.data(), 8, 3, 5) == 0xFF999999u && DecodeTexel(A4, t.data(), 8, 2, 5) == 0xCC000000u);
    t.assign(128, 0);
    t[78] = 0x7F;  // IA8: alpha then intensity
    t[79] = 0x22;
    CHECK(DecodeTexel(IA8, t.data(), 8, 3, 5) == 0x7F222222u);
    t[39] = 0x22;
    CHECK(DecodeTexel(A8, t.data(), 8, 3, 5) == 0x22000000u && DecodeTexel(I8, t.data(), 8, 3, 5) == 0xFF222222u);
}

static void TestEtc1() {
    // two 4x4 blocks of an 8x8 tile: red | green halves, then an all-zero block
    std::vector<uint8_t> t(64, 0);
    uint64_t block = 0xFull << 60 | 0xFull << 48;  // individual: r1 = 15, g2 = 15, tables 0 (+-2, +-8)
    block |= 1ull << (16 + 1);                      // texel (0, 1) negated
    std::memcpy(&t[0], &block, 8);
    CHECK(DecodeTexel(ETC1, t.data(), 8, 0, 0) == 0xFF0202FFu);  // 255 + 2 clamped, 0 + 2, 0 + 2
    CHECK(DecodeTexel(ETC1, t.data(), 8, 0, 1) == 0xFF0000FDu);  // 255 - 2
    CHECK(DecodeTexel(ETC1, t.data(), 8, 3, 2) == 0xFF02FF02u);  // the second half
    CHECK(DecodeTexel(ETC1, t.data(), 8, 4, 0) == 0xFF020202u);  // the next block
    // differential: base 5 bits, delta -1 for the second half
    block = uint64_t(16) << 59 | uint64_t(7) << 56 | 1ull << 33;
    std::memcpy(&t[0], &block, 8);
    CHECK((DecodeTexel(ETC1, t.data(), 8, 0, 0) & 0xFF) == 132 + 2 && (DecodeTexel(ETC1, t.data(), 8, 2, 0) & 0xFF) == 123 + 2);
    // ETC1A4: four bits of alpha per texel, column by column, before the color
    std::vector<uint8_t> a(128, 0);
    const uint64_t alpha = 0x5ull << (4 * (1 * 4 + 2));  // texel (1, 2)
    std::memcpy(&a[0], &alpha, 8);
    std::memcpy(&a[8], &block, 8);
    CHECK(DecodeTexel(ETC1A4, a.data(), 8, 1, 2) >> 24 == 0x55 && DecodeTexel(ETC1A4, a.data(), 8, 0, 0) >> 24 == 0);
    // a tile is 32 bytes (64 with alpha): in a 16x16 texture the second tile starts at byte 32, the third (next row) at 64
    std::vector<uint8_t> w(128, 0), wa(256, 0);
    const uint64_t red = 0xFull << 60;
    std::memcpy(&w[32], &red, 8);
    std::memcpy(&w[64 + 8], &red, 8);
    CHECK(DecodeTexel(ETC1, w.data(), 16, 8, 0) == 0xFF0202FFu && DecodeTexel(ETC1, w.data(), 16, 4, 8) == 0xFF0202FFu);
    CHECK(DecodeTexel(ETC1, w.data(), 16, 0, 0) == 0xFF020202u);
    std::memcpy(&wa[64], &alpha, 8);
    std::memcpy(&wa[64 + 8], &red, 8);
    CHECK(DecodeTexel(ETC1A4, wa.data(), 16, 9, 2) == 0x550202FFu);
}

// a command list: (data, header) then the extra words, padded to 8 bytes
struct List {
    std::vector<uint32_t> w;
    void Put(uint32_t reg, std::vector<uint32_t> data, bool consecutive = false, uint32_t mask = 0xF) {
        w.push_back(data[0]);
        w.push_back(reg | mask << 16 | uint32_t(data.size() - 1) << 20 | (consecutive ? 1u << 31 : 0));
        w.insert(w.end(), data.begin() + 1, data.end());
        if (w.size() & 1) w.push_back(0);
    }
};

static void TestCommandList() {
    Pica pica(HostOf);
    List l;
    l.Put(0x081, {0x11223344});
    l.Put(0x081, {0xAABBCCDD}, false, 0x3);           // the low two bytes only
    l.Put(0x082, {1, 2, 3}, true);                    // consecutive: 0x82, 0x83, 0x84
    l.Put(0x2CB, {5});                                 // shader code from word 5
    l.Put(0x2CC, {0xC0DE0001, 0xC0DE0002});            // the same register twice
    l.Put(0x2C0, {3});                                 // uniform c3, 24-bit floats
    const uint32_t x = ToF24(1), y = ToF24(2), z = ToF24(3), w = ToF24(4);
    l.Put(0x2C1, {w << 8 | z >> 16, (z & 0xFFFF) << 16 | y >> 8, (y & 0xFF) << 24 | x});
    l.Put(0x2C0, {0x80000004});                        // c4, 32-bit floats: w, z, y, x
    const float f[4] = {8, 7, 6, 5};
    uint32_t fw[4];
    std::memcpy(fw, f, 16);
    l.Put(0x2C1, {fw[0], fw[1], fw[2], fw[3]});
    // jump to a second buffer, which writes one register; what follows the jump never runs
    List second;
    second.Put(0x085, {0x77});
    std::memcpy(&g_mem[0x800], second.w.data(), second.w.size() * 4);
    l.Put(0x238, {uint32_t(second.w.size() * 4 / 8)});
    l.Put(0x23A, {(kBase + 0x800) >> 3});
    l.Put(0x23C, {1});
    l.Put(0x086, {0x99});
    std::memcpy(&g_mem[0], l.w.data(), l.w.size() * 4);
    pica.RunList(kBase, uint32_t(l.w.size() * 4));
    CHECK(pica.regs[0x081] == 0x1122CCDD);
    CHECK(pica.regs[0x082] == 1 && pica.regs[0x083] == 2 && pica.regs[0x084] == 3);
    CHECK(pica.vs.code[5] == 0xC0DE0001 && pica.vs.code[6] == 0xC0DE0002);
    CHECK(pica.vs.f[3][0] == 1 && pica.vs.f[3][1] == 2 && pica.vs.f[3][2] == 3 && pica.vs.f[3][3] == 4);
    CHECK(pica.vs.f[4][0] == 5 && pica.vs.f[4][3] == 8);
    CHECK(pica.regs[0x085] == 0x77 && pica.regs[0x086] == 0);

    // a chain of 600 buffers runs to its last one
    constexpr uint32_t kLinks = 600, kLink = 32;
    for (uint32_t i = 0; i < kLinks; ++i) {
        List link;
        link.Put(0x085, {i});
        link.Put(0x238, {kLink / 8});
        link.Put(0x23A, {(kBase + (i + 1) * kLink) >> 3});
        link.Put(i + 1 < kLinks ? 0x23C : 0x086, {1});
        std::memcpy(&g_mem[i * kLink], link.w.data(), kLink);
    }
    pica.RunList(kBase, kLink);
    CHECK(pica.regs[0x085] == kLinks - 1 && pica.regs[0x086] == 1);
}

// shader instructions: format 1 (two sources), MAD, flow control
constexpr uint32_t kId = 0x1B;  // swizzle xyzw
constexpr uint32_t kDesc = 0xF | kId << 5 | kId << 14 | kId << 23;
static uint32_t Op(uint32_t op, uint32_t dest, uint32_t s1, uint32_t s2 = 0) { return op << 26 | dest << 21 | s1 << 12 | s2 << 7; }
static uint32_t Flow(uint32_t op, uint32_t id, uint32_t dest, uint32_t num) { return op << 26 | id << 22 | dest << 10 | num; }

static void TestShader() {
    ShaderUnit s;
    s.swizzle[0] = kDesc;
    s.swizzle[1] = 0x8 | 0x00 << 5 | kId << 14;      // x only, src1 .xxxx
    s.swizzle[2] = 0xF | 1 << 4 | kId << 5 | kId << 14;  // -src1
    const float c[8][4] = {{2, 3, 4, 5}, {0, 0, 0, 0}, {1, 1, 1, 1}, {7, 7, 7, 7}, {9, 9, 9, 9}, {0, 0, 0, 0}, {10, 20, 30, 40}, {0, 0, 0, 0}};
    std::memcpy(s.f, c, sizeof c);
    float in[16][4] = {{1, 2, 3, 4}, {0.5f, 0.5f, 0.5f, 0.5f}};
    float out[16][4] = {};

    // MOV, MUL by a uniform, DP4, MAD, a negated swizzle, a single component write
    uint32_t p = 0;
    s.code[p++] = Op(0x13, 0x00, 0x00);                 // mov o0, v0
    s.code[p++] = Op(0x08, 0x01, 0x20, 0x00);           // mul o1, c0, v0
    s.code[p++] = Op(0x02, 0x02, 0x20, 0x00);           // dp4 o2, c0, v0
    s.code[p++] = 0x38u << 26 | 0x03 << 24 | 0x01 << 17 | 0x20 << 10 | 0x00 << 5 | 0;  // mad o3, v1, c0, v0
    s.code[p++] = Op(0x13, 0x04, 0x00) | 2;             // mov o4, -v0
    s.code[p++] = Op(0x13, 0x05, 0x26) | 1;             // mov o5.x, c6.xxxx
    s.code[p++] = Flow(0x22, 0, 0, 0);                  // end
    CHECK(RunShader(s, 0, in, out));
    CHECK(out[0][0] == 1 && out[0][3] == 4);
    CHECK(out[1][0] == 2 && out[1][1] == 6 && out[1][3] == 20);
    CHECK(out[2][0] == 2 + 6 + 12 + 20 && out[2][3] == 40);
    CHECK(out[3][0] == 2 && out[3][2] == 5 && out[3][3] == 6.5f);  // 0.5 * c0 + v0
    CHECK(out[4][1] == -2 && out[5][0] == 10 && out[5][1] == 0);

    // a loop: r0 = 0, then r0 = c2 + r0 four times (i0 = count 3, from 0, by 1)
    s.i[0][0] = 3; s.i[0][1] = 0; s.i[0][2] = 1;
    p = 0;
    s.code[p++] = Op(0x13, 0x10, 0x21);                 // mov r0, c1
    s.code[p++] = Flow(0x29, 0, 2, 0);                  // loop i0, through 2
    s.code[p++] = Op(0x00, 0x10, 0x22, 0x10);           // add r0, c2, r0
    s.code[p++] = Op(0x13, 0x00, 0x10);                 // mov o0, r0
    s.code[p++] = Flow(0x22, 0, 0, 0);
    CHECK(RunShader(s, 0, in, out) && out[0][0] == 4);

    // relative addressing in the loop: o0 = c[5 + aL] for the last aL (1), = c6
    p = 0;
    s.i[1][0] = 1; s.i[1][1] = 0; s.i[1][2] = 1;
    s.code[p++] = Flow(0x29, 1, 1, 0);                  // loop i1, through 1
    s.code[p++] = Op(0x13, 0x00, 0x25) | 3 << 19;       // mov o0, c5[aL]
    s.code[p++] = Flow(0x22, 0, 0, 0);
    CHECK(RunShader(s, 0, in, out) && out[0][0] == 10);

    // IFU on b0: then and else blocks, then a CALL and a JMPU
    p = 0;
    s.code[p++] = Flow(0x27, 0, 2, 1);                  // ifu b0: [1], else [2]
    s.code[p++] = Op(0x13, 0x00, 0x23);                 // mov o0, c3 (7)
    s.code[p++] = Op(0x13, 0x00, 0x24);                 // mov o0, c4 (9)
    s.code[p++] = Flow(0x24, 0, 6, 1);                  // call 6
    s.code[p++] = Flow(0x2D, 1, 8, 1);                  // jmpu !b1 -> 8 (num bit 0: jump when false)
    s.code[p++] = Op(0x13, 0x02, 0x23);                 // mov o2, c3 (skipped when b1 is false)
    s.code[p++] = Op(0x13, 0x01, 0x26);                 // 6: mov o1, c6
    s.code[p++] = Flow(0x22, 0, 0, 0);
    s.code[p++] = Flow(0x22, 0, 0, 0);                  // 8: end
    out[2][0] = 0;
    s.b = 1;
    CHECK(RunShader(s, 0, in, out) && out[0][0] == 7 && out[1][1] == 20 && out[2][0] == 0);
    s.b = 2;
    CHECK(RunShader(s, 0, in, out) && out[0][0] == 9 && out[2][0] == 7);

    // CMP then JMPC: x less than, so the jump is taken
    p = 0;
    s.code[p++] = 0x2Eu << 26 | 2u << 24 | 0u << 21 | 0x21 << 12 | 0x00 << 7;  // cmp c1.x < v0.x, c1.y == v0.y
    s.code[p++] = Flow(0x2C, 0, 3, 0) | 2u << 22 | 1u << 25;                   // jmpc x -> 3
    s.code[p++] = Op(0x13, 0x00, 0x23);
    s.code[p++] = Op(0x13, 0x00, 0x24);                                         // 3: mov o0, c4
    s.code[p++] = Flow(0x22, 0, 0, 0);
    CHECK(RunShader(s, 0, in, out) && out[0][0] == 9);
}

static void Write(Pica& p, uint32_t reg, uint32_t v) { p.WriteRegister(reg, v); }

static void TestDraw() {
    std::fill(g_mem.begin(), g_mem.end(), 0);
    Pica p(HostOf);
    p.vs.swizzle[0] = kDesc;
    p.vs.code[0] = Op(0x13, 0x00, 0x00);  // mov o0, v0
    p.vs.code[1] = Op(0x13, 0x01, 0x01);  // mov o1, v1
    p.vs.code[2] = Flow(0x22, 0, 0, 0);
    Write(p, 0x2BB, 0x10);                // v0, v1 from attributes 0, 1
    Write(p, 0x242, 1);                   // two attributes
    Write(p, 0x2BD, 3);                   // o0, o1
    Write(p, 0x04F, 2);
    Write(p, 0x050, 0x03020100);          // o0: position
    Write(p, 0x051, 0x0B0A0908);          // o1: color
    Write(p, 0x041, ToF24(4));            // viewport 8x8
    Write(p, 0x043, ToF24(4));
    Write(p, 0x04D, ToF24(-1));           // depth: z 0..-1 to 0..1
    Write(p, 0x11E, 8 | 7 << 12 | 1 << 24);
    Write(p, 0x117, 0);                   // RGBA8
    Write(p, 0x11D, (kBase + 0x1000) >> 3);
    Write(p, 0x113, 0xF);
    Write(p, 0x107, 0xF00);
    for (uint32_t st : {0xC0u, 0xC8u, 0xD0u, 0xD8u, 0xF0u, 0xF8u}) Write(p, st, 0x000F000F);  // previous
    Write(p, 0xC0, 0x00000000);           // stage 0: the vertex color, replaced
    Write(p, 0x25E, 1 << 8);              // a strip
    Write(p, 0x232, 0xF);                 // immediate mode
    float z = 0;
    auto vertex = [&](float x, float y, uint32_t rgba) {
        const float pos[4] = {x, y, z, 1}, col[4] = {float(rgba & 0xFF) / 255, float(rgba >> 8 & 0xFF) / 255, float(rgba >> 16 & 0xFF) / 255, 1};
        for (const float* v : {pos, col}) {
            const uint32_t X = ToF24(v[0]), Y = ToF24(v[1]), Z = ToF24(v[2]), W = ToF24(v[3]);
            Write(p, 0x233, W << 8 | Z >> 16);
            Write(p, 0x234, (Z & 0xFFFF) << 16 | Y >> 8);
            Write(p, 0x235, (Y & 0xFF) << 24 | X);
        }
    };
    // the left half of the buffer, red
    vertex(-1, -1, 0xFF);
    vertex(0, -1, 0xFF);
    vertex(-1, 1, 0xFF);
    vertex(0, 1, 0xFF);
    CHECK(p.stats.triangles == 2 && p.stats.pixels == 32);  // the diagonal both triangles share is drawn once
    auto pixel = [&](uint32_t x, uint32_t y) { return DecodeColor(Color::RGBA8, &g_mem[0x1000 + TiledOffset(x, y, 8, 4)]); };
    CHECK(pixel(0, 0) == 0xFF0000FF && pixel(3, 7) == 0xFF0000FF && pixel(4, 0) == 0 && pixel(7, 7) == 0);

    // the same buffer to linear RGB8, upside down
    p.DisplayTransfer(kBase + 0x1000, kBase + 0x2000, 8 << 16 | 8, 8 << 16 | 8, 1 | 1u << 12);
    CHECK(g_mem[0x2000 + (7 * 8 + 0) * 3 + 2] == 0xFF && g_mem[0x2000 + (7 * 8 + 4) * 3 + 2] == 0);
    // a fill with a 24-bit pattern
    p.MemoryFill(kBase + 0x3000, kBase + 0x3009, 0x00332211, 0x100);
    CHECK(g_mem[0x3000] == 0x11 && g_mem[0x3003] == 0x11 && g_mem[0x3008] == 0x33 && g_mem[0x3009] == 0);

    // frame skipping: decided at a picture's transfer, the next picture's draws and transfer are skipped
    p.skip_picture = [] { return true; };
    p.DisplayTransfer(kBase + 0x1000, kBase + 0x2000, 8 << 16 | 8, 8 << 16 | 8, 1 | 1u << 12);  // drawn, decides
    const uint64_t drawn = p.stats.pixels;
    vertex(0, -1, 0xFF00);
    vertex(1, -1, 0xFF00);
    vertex(0, 1, 0xFF00);
    vertex(1, 1, 0xFF00);
    std::fill(g_mem.begin() + 0x2000, g_mem.begin() + 0x2000 + 8 * 8 * 3, uint8_t(0x55));
    p.DisplayTransfer(kBase + 0x1000, kBase + 0x2000, 8 << 16 | 8, 8 << 16 | 8, 1 | 1u << 12);
    CHECK(p.stats.pixels == drawn && pixel(4, 0) == 0 && p.stats.skipped == 1 && g_mem[0x2000] == 0x55);
    // the screen buffer the skipped picture was meant for holds an older one: a swap to it is refused, once
    CHECK(p.TakeSkipped(kBase + 0x2000) && !p.TakeSkipped(kBase + 0x2000) && !p.TakeSkipped(kBase + 0x1000));
    // a picture drawn to a buffer clears its mark
    p.skip_picture = [] { return true; };
    p.DisplayTransfer(kBase + 0x1000, kBase + 0x2000, 8 << 16 | 8, 8 << 16 | 8, 1 | 1u << 12);  // skipped, marks
    p.skip_picture = [] { return false; };
    p.DisplayTransfer(kBase + 0x1000, kBase + 0x2000, 8 << 16 | 8, 8 << 16 | 8, 1 | 1u << 12);  // skipped (decided before)
    p.DisplayTransfer(kBase + 0x1000, kBase + 0x2000, 8 << 16 | 8, 8 << 16 | 8, 1 | 1u << 12);  // drawn
    CHECK(p.stats.skipped == 3 && !p.TakeSkipped(kBase + 0x2000));
    // never more than two swaps refused in a row, whatever is marked
    p.skip_picture = [] { return true; };
    int refused = 0;
    for (int k = 0; k < 4; ++k) {  // the first is drawn (decided before), the other three skipped
        p.DisplayTransfer(kBase + 0x1000, kBase + 0x2000, 8 << 16 | 8, 8 << 16 | 8, 1 | 1u << 12);  // skipped, marks
        refused += p.TakeSkipped(kBase + 0x2000);
    }
    CHECK(refused == 2 && p.stats.refused == 3 && p.stats.stale == 1);  // the third let through, to an older picture
    // a transfer into a tiled buffer (bloom's) is part of the picture: it does not decide the next one
    int asked = 0;
    p.skip_picture = [&asked] { return ++asked, false; };
    p.DisplayTransfer(kBase + 0x1000, kBase + 0x2000, 8 << 16 | 8, 8 << 16 | 8, 1 | 1u << 12);  // skipped, decides
    const uint64_t skipped = p.stats.skipped;
    p.DisplayTransfer(kBase + 0x1000, kBase + 0x3000, 8 << 16 | 8, 8 << 16 | 8, 1u << 5);  // tiled out: drawn, asks nothing
    CHECK(asked == 1 && p.stats.skipped == skipped);
    p.skip_picture = nullptr;

    // two flat quads cut into other triangles at one depth: the second passes "less or equal" at every pixel (a menu's
    // panels; the depth summed from three weights was off by a bit here and there, and left dots of the first)
    Write(p, 0x11C, (kBase + 0x4000) >> 3);
    Write(p, 0x115, 3);
    Write(p, 0x116, 2);                   // 24 bits
    Write(p, 0x11E, 32 | 31 << 12 | 1 << 24);
    Write(p, 0x041, ToF24(16));           // viewport 32x32
    Write(p, 0x043, ToF24(16));
    for (int k = 1; k < 20; ++k) {
        z = -float(k) / 20.3f;
        Write(p, 0x06D, k & 1);           // a z buffer, a w buffer
        for (uint32_t func : {1u, 5u}) {  // always, less or equal
            Write(p, 0x107, 1 | func << 4 | 0x1F00);
            Write(p, 0x25F, 1);           // a new strip
            const float far = func == 5 ? 3.3f : 1;
            for (float y : {-1.0f, far}) vertex(-1, y, func == 5 ? 0xFF00 : 0xFF), vertex(far, y, func == 5 ? 0xFF00 : 0xFF);
        }
        int left = 0;
        for (uint32_t y = 0; y < 32; ++y)
            for (uint32_t x = 0; x < 32; ++x) left += DecodeColor(Color::RGBA8, &g_mem[0x1000 + TiledOffset(x, y, 32, 4)]) != 0xFF00FF00;
        CHECK(left == 0);
    }

    // min with the source times zero and the destination times one, in alpha alone: the alpha is cut to 0 (a boss's
    // picture for its death, cut out of its background so)
    z = 0;
    Write(p, 0x107, 0x800);
    Write(p, 0x100, 1 << 8);
    Write(p, 0x101, 0x10360300);
    auto quad = [&] {
        Write(p, 0x25F, 1);
        for (float y : {-1.0f, 1.0f}) vertex(-1, y, 0xFF), vertex(1, y, 0xFF);
    };
    quad();
    CHECK(DecodeColor(Color::RGBA8, &g_mem[0x1000 + TiledOffset(9, 9, 32, 4)]) == 0x0000FF00);
    Write(p, 0x101, 0x01360400);          // max with the destination times zero: the source's
    quad();
    CHECK(DecodeColor(Color::RGBA8, &g_mem[0x1000 + TiledOffset(9, 9, 32, 4)]) == 0xFF00FF00);
}

// A textured quad big enough to be drawn on several threads: every pixel once, the texture mirrored across, and the
// texture's new bytes seen by the next draw (the decoded copy is compared again).
static void TestTexturedDraw() {
    std::fill(g_mem.begin(), g_mem.end(), 0);
    Pica p(HostOf);
    p.vs.swizzle[0] = kDesc;
    p.vs.code[0] = Op(0x13, 0x00, 0x00);  // mov o0, v0
    p.vs.code[1] = Op(0x13, 0x01, 0x01);  // mov o1, v1
    p.vs.code[2] = Flow(0x22, 0, 0, 0);
    Write(p, 0x2BB, 0x10);
    Write(p, 0x242, 1);
    Write(p, 0x2BD, 3);
    Write(p, 0x04F, 2);
    Write(p, 0x050, 0x03020100);          // o0: position
    Write(p, 0x051, 0x1F1F0D0C);          // o1: texture coordinates 0
    Write(p, 0x041, ToF24(64));           // viewport 128x64
    Write(p, 0x043, ToF24(32));
    Write(p, 0x11E, 128 | 63 << 12 | 1 << 24);
    Write(p, 0x117, 0);                   // RGBA8, 32 KiB at 0x4000
    Write(p, 0x11D, (kBase + 0x4000) >> 3);
    Write(p, 0x113, 0xF);
    Write(p, 0x107, 0xF00);
    for (uint32_t st : {0xC0u, 0xC8u, 0xD0u, 0xD8u, 0xF0u, 0xF8u}) Write(p, st, 0x000F000F);
    Write(p, 0xC0, 0x00030003);           // stage 0: texture 0, replaced
    Write(p, 0x080, 1);                   // texture unit 0: 8x8 RGBA8 at 0xC000, nearest, mirrored across
    Write(p, 0x082, 8 << 16 | 8);
    Write(p, 0x083, 3 << 12);
    Write(p, 0x085, (kBase + 0xC000) >> 3);
    Write(p, 0x08E, 0);
    auto texture = [&](uint32_t (*rgba)(uint32_t x)) {
        for (uint32_t y = 0; y < 8; ++y)
            for (uint32_t x = 0; x < 8; ++x) EncodeColor(Color::RGBA8, rgba(x), &g_mem[0xC000 + TiledOffset(x, y, 8, 4)]);
    };
    auto quad = [&] {
        Write(p, 0x25E, 1 << 8);
        Write(p, 0x232, 0xF);
        static const float kCorners[4][3] = {{-1, -1, 0}, {1, -1, 2}, {-1, 1, 0}, {1, 1, 2}};  // x, y, s
        for (const auto& v : kCorners) {
            const float pos[4] = {v[0], v[1], 0, 1}, uv[4] = {v[2], 0.5f, 0, 1};
            for (const float* a : {pos, uv}) {
                const uint32_t X = ToF24(a[0]), Y = ToF24(a[1]), Z = ToF24(a[2]), W = ToF24(a[3]);
                Write(p, 0x233, W << 8 | Z >> 16);
                Write(p, 0x234, (Z & 0xFFFF) << 16 | Y >> 8);
                Write(p, 0x235, (Y & 0xFF) << 24 | X);
            }
        }
    };
    auto pixel = [&](uint32_t x, uint32_t y) { return DecodeColor(Color::RGBA8, &g_mem[0x4000 + TiledOffset(x, y, 128, 4)]); };
    texture([](uint32_t x) { return 0xFF000000 | x * 16; });  // red rising across
    quad();
    CHECK(p.stats.triangles == 2 && p.stats.pixels == 128 * 64);
    bool ok = true;
    for (uint32_t y = 0; y < 64; ++y)
        for (uint32_t x = 0; x < 128; ++x) {
            const uint32_t m = x / 8, texel = m < 8 ? m : 15 - m;  // s 0..2 is 16 texels, the second 8 mirrored
            ok = ok && pixel(x, y) == (0xFF000000 | texel * 16);
        }
    CHECK(ok);
    texture([](uint32_t) { return 0xFFFF0000u; });  // blue
    quad();
    CHECK(pixel(0, 0) == 0xFFFF0000 && pixel(127, 63) == 0xFFFF0000 && pixel(64, 31) == 0xFFFF0000);
}

// Fragment lighting: one directional white light straight on, then from behind; the tables' writes.
static void TestLighting() {
    CHECK(PicaFloat(0x3C00, 10, 5) == 1.0f && PicaFloat(0xC000, 10, 5) == -2.0f && PicaFloat(0, 10, 5) == 0.0f);
    uint32_t regs[0x300] = {};
    LightTables t;
    regs[0x1C5] = 3 << 8;
    t.Write(regs, 4095);
    t.Write(regs, 2048 | (0x800 | 0x400) << 12);  // a half, then a step of -1024/2047
    CHECK(t.entries[3][0][0] == 1.0f && t.entries[3][1][1] == -1024.0f / 2047.0f && regs[0x1C5] == (3u << 8 | 2));
    Lighting l;
    CHECK(!l.Read(regs));                    // off
    regs[0x08F] = 1;
    regs[0x1C4] = 0xFFFFFFFF;                // no tables, spotlights, distance or shadows
    regs[0x140 + 2] = 255u << 20 | 255 << 10 | 255;  // light 0: white diffuse
    regs[0x140 + 5] = 0x3C00;                // at z = 1
    regs[0x140 + 9] = 1;                     // directional
    regs[0x1C0] = 51u << 20;                 // a red global ambient of 0.2
    CHECK(l.Read(regs) && l.count == 1);
    const float q[4] = {0, 0, 0, 1}, view[3] = {0, 0, -1}, tex[4][4] = {};
    float primary[4], secondary[4];
    l.Shade(t, q, view, tex, primary, secondary);
    CHECK(primary[0] == 1.0f && primary[1] == 1.0f && primary[3] == 1.0f && secondary[0] == 0.0f);
    const float back[4] = {1, 0, 0, 0};      // half a turn about x: the normal faces away
    l.Shade(t, back, view, tex, primary, secondary);
    CHECK(std::fabs(primary[0] - 0.2f) < 1e-6f && primary[1] == 0.0f);
    // the normal worked out once for a triangle gives what the quaternion gives per pixel
    float normal[3], again[4], again2[4];
    Lighting::Normal(back, normal);
    l.Shade(t, back, view, tex, again, again2, normal);
    CHECK(again[0] == primary[0] && again[1] == primary[1] && again2[0] == secondary[0]);
}

// Fog: a table of factor 0 turns a red quad into the fog's color.
static void TestFog() {
    std::fill(g_mem.begin(), g_mem.end(), 0);
    Pica p(HostOf);
    p.vs.swizzle[0] = kDesc;
    p.vs.code[0] = Op(0x13, 0x00, 0x00);
    p.vs.code[1] = Op(0x13, 0x01, 0x01);
    p.vs.code[2] = Flow(0x22, 0, 0, 0);
    Write(p, 0x2BB, 0x10);
    Write(p, 0x242, 1);
    Write(p, 0x2BD, 3);
    Write(p, 0x04F, 2);
    Write(p, 0x050, 0x03020100);
    Write(p, 0x051, 0x0B0A0908);
    Write(p, 0x041, ToF24(4));
    Write(p, 0x043, ToF24(4));
    Write(p, 0x04D, ToF24(-1));
    Write(p, 0x11E, 8 | 7 << 12 | 1 << 24);
    Write(p, 0x117, 0);
    Write(p, 0x11D, (kBase + 0x1000) >> 3);
    Write(p, 0x113, 0xF);
    Write(p, 0x107, 0xF00);
    for (uint32_t st : {0xC0u, 0xC8u, 0xD0u, 0xD8u, 0xF0u, 0xF8u}) Write(p, st, 0x000F000F);
    Write(p, 0xC0, 0x00000000);
    Write(p, 0x0E0, 5);                      // fog on
    Write(p, 0x0E1, 0x00FF0000);             // blue
    Write(p, 0x0E6, 0);
    for (int i = 0; i < 128; ++i) Write(p, 0x0E8, 0);  // factor 0: all fog
    Write(p, 0x25E, 1 << 8);
    Write(p, 0x232, 0xF);
    static const float kCorners[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    for (const float* v : kCorners) {
        const float pos[4] = {v[0], v[1], 0, 1}, col[4] = {1, 0, 0, 1};
        for (const float* a : {pos, col}) {
            const uint32_t X = ToF24(a[0]), Y = ToF24(a[1]), Z = ToF24(a[2]), W = ToF24(a[3]);
            Write(p, 0x233, W << 8 | Z >> 16);
            Write(p, 0x234, (Z & 0xFFFF) << 16 | Y >> 8);
            Write(p, 0x235, (Y & 0xFF) << 24 | X);
        }
    }
    CHECK(p.stats.pixels == 64 && DecodeColor(Color::RGBA8, &g_mem[0x1000 + TiledOffset(3, 3, 8, 4)]) == 0xFFFF0000);
}

// y2r:u's pictures: a texture bound where one was written, in its format and no smaller, is marked as a movie
static void TestMoviePicture() {
    Pica p(HostOf);
    const uint32_t tex = kBase + 0xA000;
    auto Movie = [](const Pica& q) { int w, h; return q.MovieAt(0, &w, &h); };
    p.WriteRegister(0x080, 1);
    p.WriteRegister(0x082, 64u << 16 | 32);
    p.WriteRegister(0x085, tex >> 3);
    p.WriteRegister(0x08E, 1);  // RGB8, as SMT IV's movies
    CHECK(!Movie(p));
    p.MoviePicture(tex, 1, 40, 24);
    int w = 0, h = 0;
    CHECK(p.MovieAt(0, &w, &h) && w == 40 && h == 24);
    p.MoviePicture(tex, 3, 40, 24);  // the same address in another format: the newest counts
    CHECK(!Movie(p));
    p.MoviePicture(tex, 1, 80, 24);  // wider than the texture
    CHECK(!Movie(p));
    p.MoviePicture(tex, 1, 40, 24);
    for (uint32_t i = 1; i <= 4; ++i) p.MoviePicture(tex + i * 0x1000, 1, 40, 24);  // four newer ones: the oldest goes
    CHECK(!Movie(p));
    p.MoviePicture(tex, 1, 40, 24);
    p.Reset();
    p.WriteRegister(0x080, 1);
    p.WriteRegister(0x082, 64u << 16 | 32);
    p.WriteRegister(0x085, tex >> 3);
    p.WriteRegister(0x08E, 1);
    CHECK(!Movie(p));
}

// The decoded-texture cache fills (256) while a draw binds its three units: unit 0's texels must outlive the binds
// of units 1 and 2 (they were freed and then sampled, a use-after-free ASan catches); the next draw empties it.
static void TestTextureCacheFull() {
    Pica p(HostOf);
    auto at = [](uint32_t off, uint8_t v) { std::memset(&g_mem[off], v, 256); return (kBase + off) >> 3; };
    auto unit = [&](int u, uint32_t addr) {
        static const uint32_t kRegs[3][2] = {{0x82, 0x85}, {0x92, 0x95}, {0x9A, 0x9D}};  // size, address; RGBA8
        p.WriteRegister(kRegs[u][0], 8u << 16 | 8);
        p.WriteRegister(kRegs[u][1], addr);
    };
    p.WriteRegister(0x080, 7);
    std::memset(&g_mem[0x8000], 0x11, 0x1000);
    for (uint32_t i = 0; i < 255; ++i) {  // 255 textures, each bound by a draw of its own
        unit(0, (kBase + 0x8000 + i * 8) >> 3);
        CHECK(p.Bind(0).texels);
    }
    unit(0, at(0xA000, 0x40));
    unit(1, at(0xB000, 0x80));
    unit(2, at(0xC000, 0xC0));
    const auto t0 = p.Bind(0), t1 = p.Bind(1), t2 = p.Bind(2);  // the 256th, 257th and 258th
    CHECK(t0.texels && t1.texels && t2.texels);
    bool ok = true;
    for (int i = 0; i < 64; ++i) ok = ok && t0.texels[i] == 0x40404040u && t1.texels[i] == 0x80808080u && t2.texels[i] == 0xC0C0C0C0u;
    CHECK(ok);
    unit(0, at(0xD000, 0x20));  // the next draw's first unit: the cache starts over
    CHECK(p.Bind(0).texels[0] == 0x20202020u);
}

// Unit 0's other texture types: the cube face math, shadow tests and a shadow pass's writes, then end to end a
// shadow pass into a buffer, that buffer sampled as a shadow texture, and a cube map's faces.
static void TestTextureTypes() {
    float s, t, m;
    CHECK(CubeFace(2, 0, 0, &s, &t, &m) == 0 && s == 0.5f && t == 0.5f && m == 2);
    CHECK(CubeFace(1, 0.5f, -0.5f, &s, &t, &m) == 0 && s == 0.75f && t == 0.25f);   // +x: s from -w, t from -v
    CHECK(CubeFace(-1, 0.5f, -0.5f, &s, &t, &m) == 1 && s == 0.25f && t == 0.25f);  // -x: s from w
    CHECK(CubeFace(0.5f, 1, 0.5f, &s, &t, &m) == 2 && s == 0.75f && t == 0.75f);    // +y: s from u, t from w
    CHECK(CubeFace(0.5f, -1, 0.5f, &s, &t, &m) == 3 && s == 0.75f && t == 0.25f);   // -y: t from -w
    CHECK(CubeFace(0.5f, 0.5f, 1, &s, &t, &m) == 4 && s == 0.75f && t == 0.25f);    // +z: s from u, t from -v
    CHECK(CubeFace(0.5f, 0.5f, -1, &s, &t, &m) == 5 && s == 0.25f && t == 0.25f);   // -z: s from -u
    CHECK(CubeFace(0, 0, 0, &s, &t, &m) == 5 && m == 1);
    // depth 0x123456 in alpha, blue, green; density 0xC8 in red
    CHECK(ShadowTest(0x123456C8, 0x123456) == 0xC8 && ShadowTest(0x123456C8, 0x100000) == 0xC8 && ShadowTest(0x123456C8, 0x123457) == 0);
    uint8_t px[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    ShadowWrite(px, 0x400000, 0, 0x3C00);          // nearer, no density: the depth only, top byte first
    CHECK(px[0] == 0x40 && px[1] == 0 && px[2] == 0 && px[3] == 0xFF);
    ShadowWrite(px, 0x500000, 0, 0x3C00);          // farther: nothing
    CHECK(px[0] == 0x40);
    ShadowWrite(px, 0x200000, 100, 0x3C00);        // nearer with a density (constant 1, linear 0): the density only
    CHECK(px[0] == 0x40 && px[3] == 100);
    ShadowWrite(px, 0x200000, 150, 0x3C00);        // a higher density than the one there: nothing
    CHECK(px[3] == 100);
    ShadowWrite(px, 0x200000, 150, 0x3C00u << 16);  // constant 0, linear 1: 150 / (0x200000 / 0x400000) = 300, clamped
    CHECK(px[3] == 100);
    ShadowWrite(px, 0x200000, 40, 0x4000u << 16);  // linear 2: 40 / (2 * 0.5) = 40
    CHECK(px[3] == 40);

    std::fill(g_mem.begin(), g_mem.end(), 0);
    Pica p(HostOf);
    p.vs.swizzle[0] = kDesc;
    p.vs.code[0] = Op(0x13, 0x00, 0x00);  // mov o0, v0
    p.vs.code[1] = Op(0x13, 0x01, 0x01);  // mov o1, v1
    p.vs.code[2] = Flow(0x22, 0, 0, 0);
    Write(p, 0x2BB, 0x10);
    Write(p, 0x242, 1);
    Write(p, 0x2BD, 3);
    Write(p, 0x04F, 2);
    Write(p, 0x050, 0x03020100);          // o0: position
    Write(p, 0x051, 0x100E0D0C);          // o1: texture coordinates 0 and their w
    Write(p, 0x041, ToF24(32));           // viewport 64x32
    Write(p, 0x043, ToF24(16));
    Write(p, 0x11E, 64 | 31 << 12 | 1 << 24);
    Write(p, 0x117, 0);                   // RGBA8, 8 KiB at 0x4000
    Write(p, 0x11D, (kBase + 0x4000) >> 3);
    Write(p, 0x113, 0xF);
    Write(p, 0x107, 0xF00);
    Write(p, 0x06D, 1);                   // z, not w
    for (uint32_t st : {0xC0u, 0xC8u, 0xD0u, 0xD8u, 0xF0u, 0xF8u}) Write(p, st, 0x000F000F);
    auto quad = [&](float s0, float s1, float tt, float r, float w) {  // coordinates (s, tt, r) and w across the screen
        Write(p, 0x25E, 1 << 8);
        Write(p, 0x232, 0xF);
        const float corners[4][3] = {{-1, -1, s0}, {1, -1, s1}, {-1, 1, s0}, {1, 1, s1}};
        for (const auto& v : corners) {
            const float pos[4] = {v[0], v[1], 0, 1}, uv[4] = {v[2], tt, r, w};
            for (const float* a : {pos, uv}) {
                const uint32_t X = ToF24(a[0]), Y = ToF24(a[1]), Z = ToF24(a[2]), W = ToF24(a[3]);
                Write(p, 0x233, W << 8 | Z >> 16);
                Write(p, 0x234, (Z & 0xFFFF) << 16 | Y >> 8);
                Write(p, 0x235, (Y & 0xFF) << 24 | X);
            }
        }
    };
    auto pixel = [&](uint32_t x, uint32_t y) { return DecodeColor(Color::RGBA8, &g_mem[0x4000 + TiledOffset(x, y, 64, 4)]); };

    // a shadow pass: depth 0.5, density 0 over the cleared buffer, then nearer (0.25) with density 90 from the green
    std::fill(g_mem.begin() + 0x4000, g_mem.begin() + 0x6000, 0xFF);
    Write(p, 0x100, 3);
    Write(p, 0x130, 0x3C00);              // constant 1, linear 0
    Write(p, 0x04E, ToF24(0.5f));
    Write(p, 0xC0, 0x000E000E);           // stage 0: the constant color
    Write(p, 0xC3, 0xFF0000FF);           // green 0
    quad(0, 1, 0, 0, 1);
    CHECK(g_mem[0x4000] == 0x7F && g_mem[0x4001] == 0xFF && g_mem[0x4003] == 0xFF);
    Write(p, 0x04E, ToF24(0.25f));
    Write(p, 0xC3, 0xFF005A00);           // green 90
    quad(0, 1, 0, 0, 1);
    const size_t last = 0x4000 + TiledOffset(63, 31, 64, 4);
    CHECK(g_mem[0x4000] == 0x7F && g_mem[0x4003] == 90 && g_mem[last] == 0x7F && g_mem[last + 3] == 90);

    // that buffer (its first 8x8 tile) as unit 0's shadow texture, orthographic, into a buffer at 0x8000
    Write(p, 0x100, 0);
    Write(p, 0x11D, (kBase + 0x8000) >> 3);
    Write(p, 0x04E, 0);
    Write(p, 0xC0, 0x00030003);           // stage 0: texture 0
    Write(p, 0x080, 1);
    Write(p, 0x082, 8 << 16 | 8);
    Write(p, 0x083, 2u << 28);            // shadow 2D, clamped to the edge
    Write(p, 0x085, (kBase + 0x4000) >> 3);
    Write(p, 0x08E, 0);
    Write(p, 0x08B, 1);                   // orthographic, no bias
    auto out = [&](uint32_t x, uint32_t y) { return DecodeColor(Color::RGBA8, &g_mem[0x8000 + TiledOffset(x, y, 64, 4)]); };
    quad(0, 1, 0.5f, 0, 0.25f);           // nearer than the occluder (0.5): lit, the density everywhere
    CHECK(out(0, 0) == 0x5A5A5A5Au && out(63, 31) == 0x5A5A5A5Au);
    quad(0, 1, 0.5f, 0, 0.75f);           // behind it: in the shadow
    CHECK(out(0, 0) == 0 && out(40, 20) == 0);
    Write(p, 0x08B, 1 | (0x400000 >> 1) << 1);  // bias 0.25: 0.75 - 0.25 is just in front again
    quad(0, 1, 0.5f, 0, 0.75f);
    CHECK(out(40, 20) == 0x5A5A5A5Au);

    // a cube map: six 8x8 faces of one color each at 0xC000 + face * 256, faces 1-5 by their low address bits
    for (uint32_t f = 0; f < 6; ++f)
        for (uint32_t i = 0; i < 64; ++i) EncodeColor(Color::RGBA8, 0xFF000000 | (f + 1) * 0x10, &g_mem[0xC000 + f * 256 + i * 4]);
    Write(p, 0x083, 1u << 28);            // cube
    Write(p, 0x085, (kBase + 0xC000) >> 3);
    for (uint32_t f = 1; f < 6; ++f) Write(p, 0x085 + f, ((kBase + 0xC000 + f * 256) >> 3) & 0x3FFFFF);
    const float dirs[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (uint32_t f = 0; f < 6; ++f) {
        quad(dirs[f][0], dirs[f][0], dirs[f][1], 0, dirs[f][2]);
        CHECK(out(10, 10) == (0xFF000000 | (f + 1) * 0x10) && out(60, 30) == (0xFF000000 | (f + 1) * 0x10));
    }
    Write(p, 0x083, 5u << 28);            // disabled: black and clear
    quad(0, 1, 0.5f, 0, 1);
    CHECK(out(10, 10) == 0);
}

// Mipmaps: the levels a texture has, where each one starts, the level of detail and its clamps; then end to end a
// 32x32 texture of three levels (red, green, blue) drawn smaller and smaller, the mip filter and the min filter.
static void TestMipmaps() {
    CHECK(TextureLevels(32, 32, 15u << 16) == 3 && TextureLevels(64, 16, 15u << 16) == 2 && TextureLevels(32, 32, 1u << 16) == 2 &&
          TextureLevels(32, 32, 0) == 1);
    CHECK(TextureLevelOffset(32, 32, 0) == 0 && TextureLevelOffset(32, 32, 1) == 1024 && TextureLevelOffset(32, 32, 2) == 1280 &&
          TextureLevelOffset(64, 16, 1) == 1024);
    CHECK(TextureLod(2, 0) == 1 && TextureLod(0.25f, 0) == -2 && TextureLod(1, 0x1F00) == -1 && TextureLod(1, 0x080) == 0.5f);
    CHECK(TextureLevel(5, 15u << 16, 3) == 2 && TextureLevel(-1, 15u << 16, 3) == 0 && TextureLevel(0, 15u << 16 | 1u << 24, 3) == 1 &&
          TextureLevel(1.5f, 1u << 16, 3) == 1 && TextureLevel(3, 0, 1) == 0);

    std::fill(g_mem.begin(), g_mem.end(), 0);
    Pica p(HostOf);
    p.vs.swizzle[0] = kDesc;
    p.vs.code[0] = Op(0x13, 0x00, 0x00);  // mov o0, v0
    p.vs.code[1] = Op(0x13, 0x01, 0x01);  // mov o1, v1
    p.vs.code[2] = Flow(0x22, 0, 0, 0);
    Write(p, 0x2BB, 0x10);
    Write(p, 0x242, 1);
    Write(p, 0x2BD, 3);
    Write(p, 0x04F, 2);
    Write(p, 0x050, 0x03020100);          // o0: position
    Write(p, 0x051, 0x1F1F0D0C);          // o1: texture coordinates 0
    Write(p, 0x041, ToF24(64));           // viewport 128x64
    Write(p, 0x043, ToF24(32));
    Write(p, 0x11E, 128 | 63 << 12 | 1 << 24);
    Write(p, 0x117, 0);                   // RGBA8, 32 KiB at 0x4000
    Write(p, 0x11D, (kBase + 0x4000) >> 3);
    Write(p, 0x113, 0xF);
    Write(p, 0x107, 0xF00);
    for (uint32_t st : {0xC0u, 0xC8u, 0xD0u, 0xD8u, 0xF0u, 0xF8u}) Write(p, st, 0x000F000F);
    Write(p, 0xC0, 0x00030003);           // stage 0: texture 0, replaced
    Write(p, 0x080, 1);                   // texture unit 0: 32x32 RGBA8 at 0xC000, repeated across
    Write(p, 0x082, 32 << 16 | 32);
    Write(p, 0x085, (kBase + 0xC000) >> 3);
    Write(p, 0x08E, 0);
    const uint32_t colors[3] = {0xFF0000FF, 0xFF00FF00, 0xFFFF0000};
    for (int k = 0; k < 3; ++k)
        for (uint32_t i = 0; i < uint32_t(1024 >> 2 * k); ++i)
            EncodeColor(Color::RGBA8, colors[k], &g_mem[0xC000 + (TextureLevelOffset(32, 32, k) + i) * 4]);
    auto quad = [&](float s1) {  // s from 0 to s1 across the 128 pixels: s1 / 4 texels a pixel
        Write(p, 0x25E, 1 << 8);
        Write(p, 0x232, 0xF);
        const float corners[4][3] = {{-1, -1, 0}, {1, -1, s1}, {-1, 1, 0}, {1, 1, s1}};
        for (const auto& v : corners) {
            const float pos[4] = {v[0], v[1], 0, 1}, uv[4] = {v[2], 0.5f, 0, 1};
            for (const float* a : {pos, uv}) {
                const uint32_t X = ToF24(a[0]), Y = ToF24(a[1]), Z = ToF24(a[2]), W = ToF24(a[3]);
                Write(p, 0x233, W << 8 | Z >> 16);
                Write(p, 0x234, (Z & 0xFFFF) << 16 | Y >> 8);
                Write(p, 0x235, (Y & 0xFF) << 24 | X);
            }
        }
    };
    auto pixel = [&](uint32_t x, uint32_t y) { return DecodeColor(Color::RGBA8, &g_mem[0x4000 + TiledOffset(x, y, 128, 4)]); };
    auto draw = [&](uint32_t params, uint32_t lod, float s1) {
        Write(p, 0x083, params | 2 << 12);
        Write(p, 0x084, lod);
        quad(s1);
        return pixel(40, 20);
    };
    const uint32_t all = 15u << 16;
    CHECK(draw(0, all, 1) == colors[0]);    // magnified: the first level
    CHECK(draw(0, all, 8) == colors[1]);    // 2 texels a pixel: level 1
    CHECK(draw(0, all, 16) == colors[2]);   // 4: level 2
    CHECK(draw(0, all, 64) == colors[2]);   // 16: the last level there is
    CHECK(draw(0, all | 0x1F00, 8) == colors[0]);  // bias -1
    CHECK(draw(0, 0, 8) == colors[0]);      // max level 0: no mipmaps
    CHECK(draw(0, 1u << 16, 16) == colors[1]);     // max level 1
    CHECK(draw(0, all | 1u << 24, 1) == colors[1]);  // min level 1
    CHECK(draw(0, all, 8 * 1.32f) == colors[1] && draw(0, all, 8 * 1.52f) == colors[2]);  // nearest level: rounded
    const uint32_t mid = draw(1u << 24, all, 8 * std::sqrt(2.0f));  // linear between levels 1 and 2, halfway
    CHECK((mid & 0xFF) == 0 && (mid >> 8 & 0xFF) >= 126 && (mid >> 8 & 0xFF) <= 129 && (mid >> 16 & 0xFF) >= 126 &&
          (mid >> 16 & 0xFF) <= 129 && mid >> 24 == 0xFF);

    // the min filter: an 8x8 texture of black and white columns, one level, nearest when magnified
    Write(p, 0x082, 8 << 16 | 8);
    for (uint32_t y = 0; y < 8; ++y)
        for (uint32_t x = 0; x < 8; ++x) EncodeColor(Color::RGBA8, x & 1 ? 0xFFFFFFFF : 0xFF000000, &g_mem[0xC000 + TiledOffset(x, y, 8, 4)]);
    const uint32_t minified = draw(1u << 2, 0, 32);  // 2 texels a pixel, linear: between a black and a white column
    CHECK((minified & 0xFF) >= 126 && (minified & 0xFF) <= 129);
    const uint32_t nearest = draw(0, 0, 32);
    CHECK(nearest == 0xFF000000 || nearest == 0xFFFFFFFF);
    const uint32_t magnified = draw(1u << 2, 0, 8);  // 0.5 texels a pixel: the mag filter, nearest
    CHECK(magnified == 0xFF000000 || magnified == 0xFFFFFFFF);
}

// TextureCopy counts input and output lines apart: 32-byte input lines with a 16-byte gap into 48-byte output
// lines with a 16-byte gap; a line of the output ends in the middle of the second input line
static void TestTextureCopyWidths() {
    std::fill(g_mem.begin(), g_mem.end(), uint8_t(0));
    for (uint32_t i = 0; i < 0x100; ++i) g_mem[0x1000 + i] = uint8_t(i);
    Pica pica(HostOf);
    pica.TextureCopy(kBase + 0x1000, kBase + 0x2000, 96, 2 | 1 << 16, 3 | 1 << 16);
    std::vector<uint8_t> want;  // input bytes 0-31, 48-79, 96-127 (gaps skipped)
    for (uint32_t row = 0; row < 3; ++row)
        for (uint32_t i = 0; i < 32; ++i) want.push_back(uint8_t(row * 48 + i));
    bool ok = true;
    for (uint32_t i = 0; i < 96; ++i) {  // output lines of 48, 16 skipped between them
        const uint32_t at = 0x2000 + i / 48 * 64 + i % 48;
        ok = ok && g_mem[at] == want[i];
    }
    CHECK(ok);
    CHECK(g_mem[0x2000 + 48] == 0 && g_mem[0x2000 + 63] == 0);  // the output gap is left alone
}

int main() {
    TestMoviePicture();
    TestFormats();
    TestEtc1();
    TestCommandList();
    TestShader();
    TestDraw();
    TestTexturedDraw();
    TestTextureTypes();
    TestMipmaps();
    TestLighting();
    TestFog();
    TestTextureCacheFull();
    TestTextureCopyWidths();
    std::printf("unit_test_ctr_gpu: %d checks passed\n", g_checks);
    return 0;
}
