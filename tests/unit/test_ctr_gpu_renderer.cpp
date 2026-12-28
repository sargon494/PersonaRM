// Tests for the 3DS GPU renderer (src/ctr/gpu/pica_gpu.h): the state that picks pipelines and fills the shader's
// constant buffer, and surface bookkeeping, without a GPU; then, on a GPU device (skipped without one), the same draws
// with the software rasterizer and the GPU compared byte for byte in guest memory, and two buffer shapes sharing one
// address (SMT IV draws both screens there) kept on the GPU without reading anything back. No game data.
#undef NDEBUG
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <SDL3/SDL.h>

#include "ctr/gpu/pica_gpu.h"

using namespace personarm::ctr::gpu;

static int g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

constexpr uint32_t kBase = 0x20000000;
static std::vector<uint8_t> g_mem[2] = {std::vector<uint8_t>(0x100000), std::vector<uint8_t>(0x100000)};  // software, GPU
static uint8_t* GuestMem(int m, uint32_t pa, uint32_t size) {
    return pa >= kBase && pa - kBase + uint64_t(size) <= g_mem[m].size() ? &g_mem[m][pa - kBase] : nullptr;
}

static uint32_t ToF24(float f) {
    uint32_t b;
    std::memcpy(&b, &f, 4);
    const uint32_t sign = b >> 31, e = b >> 23 & 0xFF;
    return e == 0 ? sign << 23 : sign << 23 | (e - 64) << 16 | (b & 0x7FFFFF) >> 7;
}
constexpr uint32_t kId = 0x1B, kDesc = 0xF | kId << 5 | kId << 14 | kId << 23;
static uint32_t Op(uint32_t op, uint32_t dest, uint32_t s1) { return op << 26 | dest << 21 | s1 << 12; }
static void W(Pica& p, uint32_t reg, uint32_t v) { p.WriteRegister(reg, v); }

static void TestState() {
    uint32_t regs[0x300] = {};
    // blending off: the blend register does not count; the write mask does, without alpha on a buffer that has none
    regs[0x101] = 0x76540321;
    regs[0x107] = 0xF00;
    regs[0x113] = 0xF;
    const uint64_t off = PipelineKey(regs, false, true);
    CHECK(PipelineKey(regs, false, false) != off && (PipelineKey(regs, false, false) >> 33 & 0xF) == 7 && (off >> 33 & 0xF) == 0xF);
    regs[0x101] = 0x12345678;
    CHECK(PipelineKey(regs, false, true) == off);
    regs[0x100] = 1 << 8;  // blending on: equations and factors in the key
    const uint64_t on = PipelineKey(regs, false, true);
    CHECK(on != off && (on >> 32 & 1) && (on & 0xFFFF0707u) == (0x12345678u & 0xFFFF0707u));
    // min and max count their factors: with a side times zero they are sums, else the host's own
    auto blend = [&](uint32_t v) { regs[0x101] = v; return uint32_t(PipelineKey(regs, false, true)); };
    CHECK(blend(0x10360300) == 0x00360000);  // alpha min(0, dst): 0
    CHECK(blend(0x01360400) == 0x01360000);  // alpha max(src, 0): src
    CHECK(blend(0x76100004) == 0x76100000 && blend(0x11110403) == 0x11110403);
    regs[0x113] = 0;  // color writes off: no channel written
    CHECK((PipelineKey(regs, false, true) >> 33 & 0xF) == 0);
    // depth: the function only while the test is on (else always), the write bit, the attachment
    regs[0x107] = 1 | 5 << 4 | 1 << 12;
    regs[0x115] = 3;
    const uint64_t d = PipelineKey(regs, true, true);
    CHECK((d >> 37 & 7) == 5 && (d >> 40 & 1) && (d >> 41 & 1) && !(PipelineKey(regs, false, true) >> 41 & 1));
    regs[0x107] = 1 << 12;
    CHECK((PipelineKey(regs, true, true) >> 37 & 7) == 1);

    // the constant buffer: combiners as written, textures only for units that are on and bound
    std::memset(regs, 0, sizeof regs);
    regs[0xC0] = 0x00030003, regs[0xC1] = 0x11, regs[0xC2] = 0x00010001, regs[0xC3] = 0xFF00FF00, regs[0xC4] = 0x00010002;
    regs[0x080] = 1;
    regs[0x107] = 1;
    regs[0x116] = 3;
    const uint32_t texels[4] = {};
    BoundTexture tex[3];
    tex[0].texels = texels, tex[0].w = 2, tex[0].h = 2, tex[0].params = 2;
    tex[1] = tex[0];
    static float fog[128][2];
    FragState s;
    ReadFragState(regs, fog, tex, nullptr, &s);
    CHECK(s.tev[0][0] == 0x00030003 && s.tev[0][1] == 0x11 && s.tev[0][2] == 0x00010001 && s.tev[0][3] == 0x00010002 && s.konst[0] == 0xFF00FF00);
    CHECK(s.tex[0][2] == 2 && s.tex[0][0] == 2 && s.tex[1][2] == 0);  // unit 1 is off
    CHECK(s.depth[3] == 16777215.0f && s.extra[2] == 0);
    regs[0x116] = 0;
    ReadFragState(regs, fog, tex, nullptr, &s);
    CHECK(s.depth[3] == 65535.0f);
    // the same state hashes the same, a changed register does not
    FragState t;
    ReadFragState(regs, fog, tex, nullptr, &t);
    CHECK(HashBytes(&s, sizeof s) == HashBytes(&t, sizeof t));
    regs[0xC3] = 1;
    ReadFragState(regs, fog, tex, nullptr, &t);
    CHECK(HashBytes(&s, sizeof s) != HashBytes(&t, sizeof t));

    // lighting is read only by a combiner input that uses it: source 1 in stage 0's first color input
    std::memset(regs, 0, sizeof regs);
    for (uint32_t st : {0xC0u, 0xC8u, 0xD0u, 0xD8u, 0xF0u, 0xF8u}) regs[st] = 0x000F000F;  // all pass the previous on
    CHECK(!CombinersReadLighting(regs));
    regs[0xC0] = 0x000F0001;
    CHECK(CombinersReadLighting(regs));
    regs[0xC0] = 0x000F0010;  // the second input of a replace is not read
    CHECK(!CombinersReadLighting(regs));
    regs[0xC2] = 1;           // a modulate reads it
    CHECK(CombinersReadLighting(regs));

    // surfaces: bytes by kind and format, overlaps by memory
    Surface a;
    a.addr = 0x1000, a.w = 8, a.h = 8, a.format = uint32_t(Color::RGB565), a.kind = Surface::kColor;
    CHECK(a.Bytes() == 128 && a.Overlaps(0x107F, 1) && !a.Overlaps(0x1080, 4) && !a.Overlaps(0xFFC, 4));
    a.kind = Surface::kDepth, a.format = 3;
    CHECK(a.Bytes() == 256 && a.Same(0x1000, 8, 8, 3, Surface::kDepth) && !a.Same(0x1000, 8, 8, 3, Surface::kColor));
    a.format = 2;
    CHECK(a.Bytes() == 192);
}

// a draw set up as test_ctr_gpu's: vertex shader copying position and one more attribute, an RGBA8 buffer
static void Setup(Pica& p, uint32_t w, uint32_t h, uint32_t color, uint32_t out1) {
    p.vs.swizzle[0] = kDesc;
    p.vs.code[0] = Op(0x13, 0x00, 0x00);
    p.vs.code[1] = Op(0x13, 0x01, 0x01);
    p.vs.code[2] = 0x22u << 26;
    W(p, 0x2BB, 0x10);
    W(p, 0x242, 1);
    W(p, 0x2BD, 3);
    W(p, 0x04F, 2);
    W(p, 0x050, 0x03020100);
    W(p, 0x051, out1);
    W(p, 0x041, ToF24(float(w) / 2));
    W(p, 0x043, ToF24(float(h) / 2));
    W(p, 0x04D, ToF24(-1));
    W(p, 0x11E, w | (h - 1) << 12 | 1 << 24);
    W(p, 0x117, 0);
    W(p, 0x11D, color >> 3);
    W(p, 0x113, 0xF);
    W(p, 0x107, 0xF00);
    for (uint32_t st : {0xC0u, 0xC8u, 0xD0u, 0xD8u, 0xF0u, 0xF8u}) W(p, st, 0x000F000F);
}
static void Quad(Pica& p, const float (*corners)[4], const float (*attr)[4]) {
    W(p, 0x25E, 1 << 8);
    W(p, 0x232, 0xF);
    for (int i = 0; i < 4; ++i)
        for (const float* a : {corners[i], attr[i]}) {
            const uint32_t X = ToF24(a[0]), Y = ToF24(a[1]), Z = ToF24(a[2]), Wc = ToF24(a[3]);
            W(p, 0x233, Wc << 8 | Z >> 16);
            W(p, 0x234, (Z & 0xFFFF) << 16 | Y >> 8);
            W(p, 0x235, (Y & 0xFF) << 24 | X);
        }
}
static const float kFull[4][4] = {{-1, -1, 0, 1}, {1, -1, 0, 1}, {-1, 1, 0, 1}, {1, 1, 0, 1}};

// Draws `scene` on both backends and compares the buffer's bytes (the GPU's read back through Pica::SyncMemory).
template <class F> static int Compare(PicaGpu& gpu, uint32_t color, uint32_t bytes, F scene, int tolerance) {
    std::fill(g_mem[0].begin(), g_mem[0].end(), 0);
    std::fill(g_mem[1].begin(), g_mem[1].end(), 0);
    Pica sw([](uint32_t pa, uint32_t n) { return GuestMem(0, pa, n); }), hw([](uint32_t pa, uint32_t n) { return GuestMem(1, pa, n); });
    gpu.Attach(&hw);
    scene(sw);
    scene(hw);
    hw.SyncMemory(color, bytes);
    gpu.Attach(nullptr);
    int worst = 0;
    for (uint32_t i = 0; i < bytes; ++i) worst = std::max(worst, std::abs(int(g_mem[0][color - kBase + i]) - int(g_mem[1][color - kBase + i])));
    if (worst > tolerance) std::fprintf(stderr, "difference %d\n", worst);
    return worst;
}

static void TestDraws(PicaGpu& gpu) {
    const uint32_t color = kBase + 0x10000;
    // a gouraud quad over a 64x32 buffer: rasterized, interpolated, the combiner's replace
    CHECK(Compare(gpu, color, 64 * 32 * 4, [&](Pica& p) {
        Setup(p, 64, 32, color, 0x0B0A0908);
        W(p, 0xC0, 0);
        const float col[4][4] = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 1, 1, 1}};
        Quad(p, kFull, col);
    }, 2) <= 2);
    // a texture mirrored across, nearest and then bilinear, modulated by a constant color in stage 1
    for (uint32_t filter : {0u, 2u}) {
        CHECK(Compare(gpu, color, 64 * 32 * 4, [&](Pica& p) {
            Setup(p, 64, 32, color, 0x1F1F0D0C);
            for (uint32_t y = 0; y < 8; ++y)
                for (uint32_t x = 0; x < 8; ++x) EncodeColor(Color::RGBA8, 0xFF000000 | x * 30 | (y * 30) << 8, p.Memory(kBase + 0x30000 + TiledOffset(x, y, 8, 4), 4));
            W(p, 0x0C0, 0x00030003);
            W(p, 0x0C8, 0x00E0000F | 0xE << 4);  // previous x constant
            W(p, 0x0CA, 0x00010001);
            W(p, 0x0CB, 0xFF80C0FF);
            W(p, 0x080, 1);
            W(p, 0x082, 8 << 16 | 8);
            W(p, 0x083, 3u << 12 | 2u << 8 | filter);
            W(p, 0x085, (kBase + 0x30000) >> 3);
            W(p, 0x08E, 0);
            const float uv[4][4] = {{0, 0, 0, 1}, {2, 0, 0, 1}, {0, 1.5f, 0, 1}, {2, 1.5f, 0, 1}};
            Quad(p, kFull, uv);
        }, 2) <= 2);
    }
    // a 32x32 texture of three levels drawn 2.6 texels a pixel: nearest level, then linear between levels, min filter
    // linear, mag filter nearest
    for (uint32_t mip : {0u, 1u << 24}) {
        CHECK(Compare(gpu, color, 64 * 32 * 4, [&](Pica& p) {
            Setup(p, 64, 32, color, 0x1F1F0D0C);
            for (int k = 0; k < 3; ++k)
                for (uint32_t y = 0; y < uint32_t(32 >> k); ++y)
                    for (uint32_t x = 0; x < uint32_t(32 >> k); ++x)
                        EncodeColor(Color::RGBA8, 0xFF000000 | (x * 7 + uint32_t(k) * 40) | (y * 7) << 8 | uint32_t(k) * 100 << 16,
                                    p.Memory(kBase + 0x30000 + uint32_t(TextureLevelOffset(32, 32, k)) * 4 + TiledOffset(x, y, 32 >> k, 4), 4));
            W(p, 0x0C0, 0x00030003);
            W(p, 0x080, 1);
            W(p, 0x082, 32 << 16 | 32);
            W(p, 0x083, 2u << 12 | 2u << 8 | 4u | mip);
            W(p, 0x084, 15u << 16);
            W(p, 0x085, (kBase + 0x30000) >> 3);
            W(p, 0x08E, 0);
            const float uv[4][4] = {{0, 0, 0, 1}, {5.2f, 0, 0, 1}, {0, 2.6f, 0, 1}, {5.2f, 2.6f, 0, 1}};
            Quad(p, kFull, uv);
        }, 2) <= 2);
    }
    // alpha blending over a filled buffer, then fog
    CHECK(Compare(gpu, color, 64 * 32 * 4, [&](Pica& p) {
        Setup(p, 64, 32, color, 0x0B0A0908);
        p.MemoryFill(color, color + 64 * 32 * 4, 0x80402010, 0x200);
        W(p, 0xC0, 0);
        W(p, 0x100, 1 << 8);
        W(p, 0x101, 0x76760000);  // src alpha, 1 - src alpha
        const float col[4][4] = {{1, 0, 0, 0.5f}, {1, 0, 0, 0.5f}, {0, 1, 0, 0.25f}, {0, 1, 0, 0.25f}};
        Quad(p, kFull, col);
    }, 2) <= 2);
    CHECK(Compare(gpu, color, 64 * 32 * 4, [&](Pica& p) {
        Setup(p, 64, 32, color, 0x0B0A0908);
        W(p, 0xC0, 0);
        W(p, 0x0E0, 5);
        W(p, 0x0E1, 0x00FF0000);
        W(p, 0x0E6, 0);
        for (int i = 0; i < 128; ++i) W(p, 0x0E8, uint32_t(i * 16) << 13);  // more fog farther
        const float corners[4][4] = {{-1, -1, 0, 1}, {1, -1, -1, 1}, {-1, 1, 0, 1}, {1, 1, -1, 1}};
        const float col[4][4] = {{1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1}};
        Quad(p, corners, col);
    }, 3) <= 3);
}

// A movie picture (y2r:u's, Pica::MoviePicture) enlarged: smooth is the software's bilinear, sharp (Catmull-Rom)
// keeps a gradient within a step or two of it; off leaves the game's own nearest sampling.
static void TestMovie(PicaGpu& gpu) {
    const uint32_t color = kBase + 0x10000, tex = kBase + 0x30000;
    // the GPU's draw asks for nearest (as SMT IV does), the software's for `sw_filter`
    auto run = [&](uint32_t sw_filter, int tolerance) {
        return Compare(gpu, color, 64 * 32 * 4, [&](Pica& p) {
            Setup(p, 64, 32, color, 0x1F1F0D0C);
            for (uint32_t y = 0; y < 8; ++y)
                for (uint32_t x = 0; x < 8; ++x) EncodeColor(Color::RGBA8, 0xFF000000 | x * 30 | (y * 30) << 8, p.Memory(tex + TiledOffset(x, y, 8, 4), 4));
            p.MoviePicture(tex, 0, 8, 8);
            W(p, 0x0C0, 0x00030003);
            W(p, 0x080, 1);
            W(p, 0x082, 8 << 16 | 8);
            W(p, 0x083, p.backend ? 0 : sw_filter);  // clamped to the edge
            W(p, 0x085, tex >> 3);
            W(p, 0x08E, 0);
            const float uv[4][4] = {{0, 0, 0, 1}, {1, 0, 0, 1}, {0, 1, 0, 1}, {1, 1, 0, 1}};
            Quad(p, kFull, uv);
        }, tolerance);
    };
    gpu.movie_filter = 1;
    CHECK(run(2, 2) <= 2);
    gpu.movie_filter = 2;
    CHECK(run(2, 12) <= 12);  // a gradient is kept inside; the edges clamp
    gpu.movie_filter = 0;
    CHECK(run(0, 2) <= 2);
    gpu.movie_filter = 2;
}

// A band of whole rows filled over a drawn buffer (SMT IV under a movie): filled on the GPU in its place, and memory's
// copy of the band is sent on without reading the buffer back; the whole buffer then matches the software's.
static void TestBandFill(PicaGpu& gpu) {
    const uint32_t color = kBase + 0x10000, strip = 64 * 8 * 4;  // 8 rows of the 64x32 RGBA8 buffer
    const uint64_t readbacks = gpu.counters.readbacks;
    CHECK(Compare(gpu, color, 64 * 32 * 4, [&](Pica& p) {
        Setup(p, 64, 32, color, 0x0B0A0908);
        W(p, 0xC0, 0);
        const float col[4][4] = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 1, 1, 1}};
        Quad(p, kFull, col);
        p.MemoryFill(color + strip, color + 3 * strip, 0xFF00FF00, 0x200);  // rows 8-23
        p.SyncMemory(color + strip, 2 * strip);  // the band: memory has it already
        p.SyncMemory(color + 2 * strip, strip);
    }, 2) <= 2);
    CHECK(gpu.counters.readbacks == readbacks + 1);  // the compared buffer only
    for (uint32_t i = strip; i < 3 * strip; i += 4) CHECK(GuestMem(1, color + i, 4) && std::memcmp(GuestMem(1, color + i, 4), GuestMem(0, color + i, 4), 4) == 0);
}

// A buffer drawn, then sampled by the next draw into another (render to texture): the GPU samples its own picture,
// nothing read back, and the result matches the software's, orientation included.
static void TestDrawnTexture(PicaGpu& gpu) {
    const uint32_t color = kBase + 0x10000, target = kBase + 0x30000;
    const uint64_t readbacks = gpu.counters.readbacks;
    CHECK(Compare(gpu, color, 64 * 32 * 4, [&](Pica& p) {
        Setup(p, 32, 32, target, 0x0B0A0908);  // a gradient into a 32x32 buffer
        W(p, 0xC0, 0);
        const float col[4][4] = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 1, 1, 1}};
        const float corner[4][4] = {{-1, -1, 0, 1}, {0.5f, -1, 0, 1}, {-1, 1, 0, 1}, {0.5f, 1, 0, 1}};
        p.MemoryFill(target, target + 32 * 32 * 4, 0xFF000000, 0x200);
        Quad(p, corner, col);
        Setup(p, 64, 32, color, 0x1F1F0D0C);  // sampled across a 64x32 buffer
        W(p, 0x0C0, 0x00030003);
        W(p, 0x080, 1);
        W(p, 0x082, 32 << 16 | 32);
        W(p, 0x083, 0);
        W(p, 0x085, target >> 3);
        W(p, 0x08E, 0);
        const float uv[4][4] = {{0, 0, 0, 1}, {1, 0, 0, 1}, {0, 1, 0, 1}, {1, 1, 0, 1}};
        Quad(p, kFull, uv);
    }, 2) <= 2);
    CHECK(gpu.counters.readbacks == readbacks + 1);  // the compared buffer only
}

// Two shapes at one address, as SMT IV's screens: each filled then drawn, the pictures transferred on the GPU; nothing
// is read back after the first frame until the CPU side asks for a picture, and that picture is right.
static void TestSharedAddress(PicaGpu& gpu) {
    std::fill(g_mem[1].begin(), g_mem[1].end(), 0);
    Pica p([](uint32_t pa, uint32_t n) { return GuestMem(1, pa, n); });
    gpu.Attach(&p);
    const uint32_t color = kBase + 0x10000, out[2] = {kBase + 0x20000, kBase + 0x28000};
    PicaGpu::Counters before{};
    for (int frame = 0; frame < 4; ++frame)
        for (int screen = 0; screen < 2; ++screen) {
            if (frame == 1 && screen == 0) before = gpu.counters;  // the first frame makes the surfaces from memory
            const uint32_t w = screen ? 32 : 64, h = screen ? 64 : 32;
            Setup(p, w, h, color, 0x0B0A0908);
            p.MemoryFill(color, color + w * h * 4, 0xFF000000, 0x200);
            W(p, 0xC0, 0);
            const float c = screen ? 1.0f : 0.5f, col[4][4] = {{c, 0, 0, 1}, {c, 0, 0, 1}, {c, 0, 0, 1}, {c, 0, 0, 1}};
            const float half[4][4] = {{-1, -1, 0, 1}, {0, -1, 0, 1}, {-1, 1, 0, 1}, {0, 1, 0, 1}};
            Quad(p, half, col);
            p.DisplayTransfer(color, out[screen], h << 16 | w, h << 16 | w, 0 << 8 | 0 << 12);  // RGBA8 to linear RGBA8
        }
    CHECK(gpu.counters.readbacks == before.readbacks && gpu.counters.uploads == before.uploads);
    p.SyncMemory(out[0], 64 * 32 * 4);
    p.SyncMemory(out[1], 32 * 64 * 4);
    CHECK(gpu.counters.readbacks == before.readbacks + 2);
    auto px = [&](int s, uint32_t x, uint32_t y, uint32_t w) { return DecodeColor(Color::RGBA8, &g_mem[1][out[s] - kBase + (y * w + x) * 4]); };
    const uint32_t fill = 0x000000FF;  // the fill's bytes, read as RGBA8
    CHECK(px(0, 0, 0, 64) == 0xFF000080 && px(0, 0, 31, 64) == 0xFF000080 && px(0, 63, 31, 64) == fill);  // the left half drawn, half red
    CHECK(px(1, 0, 63, 32) == 0xFF0000FF && px(1, 31, 0, 32) == fill);
    gpu.Attach(nullptr);
}

// The present path: a top-screen picture (a 240x400 linear buffer, stored a column at a time from the bottom up) shown
// through ScreenTexture on a window's renderer matches the CPU's reading of the same bytes (Runtime::Screen).
static void TestScreenTexture(PicaGpu& gpu, SDL_Renderer* ren) {
    std::fill(g_mem[1].begin(), g_mem[1].end(), 0);
    Pica p([](uint32_t pa, uint32_t n) { return GuestMem(1, pa, n); });
    gpu.Attach(&p);
    const uint32_t color = kBase + 0x00000, out = kBase + 0x60000;  // 240x400x4 bytes each, apart
    Setup(p, 240, 400, color, 0x0B0A0908);
    p.MemoryFill(color, color + 240 * 400 * 4, 0xFF000000, 0x200);
    W(p, 0xC0, 0);
    const float col[4][4] = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 1, 1, 1}};
    const float part[4][4] = {{-1, -1, 0, 1}, {0.5f, -1, 0, 1}, {-1, 0.25f, 0, 1}, {0.5f, 0.25f, 0, 1}};
    Quad(p, part, col);
    p.DisplayTransfer(color, out, 400u << 16 | 240, 400u << 16 | 240, 0);
    SDL_Texture* t = gpu.ScreenTexture(0, out, Color::RGBA8, 240 * 4, 400, ren);
    CHECK(t != nullptr);
    SDL_Texture* target = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, 400, 240);
    CHECK(target && SDL_SetRenderTarget(ren, target));
    SDL_SetTextureScaleMode(t, SDL_SCALEMODE_NEAREST);
    SDL_RenderTexture(ren, t, nullptr, nullptr);
    SDL_Surface* shot = SDL_RenderReadPixels(ren, nullptr);
    SDL_SetRenderTarget(ren, nullptr);
    CHECK(shot != nullptr);
    SDL_Surface* rgba = SDL_ConvertSurface(shot, SDL_PIXELFORMAT_ABGR8888);
    CHECK(rgba && rgba->w == 400 && rgba->h == 240);
    p.SyncMemory(out, 240 * 400 * 4);
    int worst = 0;
    for (uint32_t y = 0; y < 240; ++y)
        for (uint32_t x = 0; x < 400; ++x) {
            const uint32_t cpu = DecodeColor(Color::RGBA8, &g_mem[1][out - kBase + x * 240 * 4 + (239 - y) * 4]);
            const uint8_t* g = static_cast<const uint8_t*>(rgba->pixels) + y * rgba->pitch + x * 4;
            for (int c = 0; c < 3; ++c) worst = std::max(worst, std::abs(int(g[c]) - int(cpu >> (8 * c) & 0xFF)));
        }
    if (worst > 2) std::fprintf(stderr, "screen texture differs by %d\n", worst);
    CHECK(worst <= 2);
    SDL_DestroySurface(rgba);
    SDL_DestroySurface(shot);
    SDL_DestroyTexture(target);
    gpu.Attach(nullptr);
}

int main() {
    TestState();
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::printf("unit_test_ctr_gpu_renderer: %d checks passed; no video (%s): GPU part skipped\n", g_checks, SDL_GetError());
        return 0;
    }
    // a hidden window's GPU renderer, as personarm_ctr's window uses, else a device of its own
    SDL_Window* win = SDL_CreateWindow("test", 400, 240, SDL_WINDOW_HIDDEN);
    SDL_Renderer* ren = win ? SDL_CreateGPURenderer(nullptr, win) : nullptr;
    PicaGpu gpu;
    std::string err;
    if (!gpu.Init(1, &err, ren ? SDL_GetGPURendererDevice(ren) : nullptr)) {
        std::printf("unit_test_ctr_gpu_renderer: %d checks passed; no GPU device (%s): GPU part skipped\n", g_checks, err.c_str());
        SDL_Quit();
        return 0;
    }
    TestMovie(gpu);
    TestDraws(gpu);
    TestBandFill(gpu);
    TestDrawnTexture(gpu);
    TestSharedAddress(gpu);
    if (ren) TestScreenTexture(gpu, ren);
    else std::printf("no GPU renderer for a window: the present path is not checked\n");
    std::printf("unit_test_ctr_gpu_renderer: %d checks passed (%s)\n", g_checks, gpu.Driver());
    gpu.Shutdown();
    if (ren) SDL_DestroyRenderer(ren);
    if (win) SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
