// GPU rasterizer conformance: synthetic GP0 streams with hand-derived expected VRAM pixels.
// Rules come from psx-spx "GPU" sections (Render Polygon/Line/Rectangle Commands, Rendering
// Attributes, Semi-Transparency, Dithering, Mask Bit, Memory Transfer Commands).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include "rendering/edge_fill.h"
#include "rendering/ps1_gpu.h"
#include "rendering/widescreen_2d.h"

using personarm::Ps1Gpu;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK_EQ(name, got, want)                                                          \
    do {                                                                                   \
        ++g_checks;                                                                        \
        uint32_t g_ = (got), w_ = (want);                                                  \
        if (g_ != w_) {                                                                    \
            ++g_failures;                                                                  \
            std::printf("  FAIL %s: %s = 0x%08X, want 0x%08X\n", name, #got, g_, w_);      \
        }                                                                                  \
    } while (0)

static void Send(Ps1Gpu& gpu, std::initializer_list<uint32_t> words) {
    for (uint32_t w : words) gpu.WriteGP0(w);
}

static uint32_t XY(int32_t x, int32_t y) {
    return (static_cast<uint32_t>(x) & 0xFFFF) | (static_cast<uint32_t>(y) << 16);
}

// Full-VRAM drawing area, zero offset, E1 = 0.
static void FullArea(Ps1Gpu& gpu) {
    Send(gpu, {0xE3000000, 0xE4000000 | 1023 | (511 << 10), 0xE5000000, 0xE1000000});
}

static uint32_t CountSet(const Ps1Gpu& gpu, int x0, int y0, int w, int h) {
    uint32_t n = 0;
    for (int y = y0; y < y0 + h; ++y)
        for (int x = x0; x < x0 + w; ++x)
            if (gpu.ReadVram(x, y) != 0) ++n;
    return n;
}

static uint16_t Gray(int v5) { return static_cast<uint16_t>(v5 * 0x421); }

static void TestFillRule() {
    Ps1Gpu gpu;
    FullArea(gpu);
    // Flat red triangle (0,0),(4,0),(0,4): top/left edges in, hypotenuse (right) out -> x+y<=3.
    Send(gpu, {0x200000FF, XY(0, 0), XY(4, 0), XY(0, 4)});
    CHECK_EQ("tri count", CountSet(gpu, 0, 0, 8, 8), 10);
    CHECK_EQ("tri (0,0)", gpu.ReadVram(0, 0), 0x001F);
    CHECK_EQ("tri (3,0)", gpu.ReadVram(3, 0), 0x001F);
    CHECK_EQ("tri (1,2)", gpu.ReadVram(1, 2), 0x001F);
    CHECK_EQ("tri (4,0)", gpu.ReadVram(4, 0), 0);
    CHECK_EQ("tri (0,4)", gpu.ReadVram(0, 4), 0);
    CHECK_EQ("tri (2,2)", gpu.ReadVram(2, 2), 0);

    // Additive quad 4x4: shared diagonal must not be drawn twice (8 + 8 would give 16).
    Send(gpu, {0xE1000020}); // semi mode 1
    Send(gpu, {0x2A404040, XY(100, 0), XY(104, 0), XY(100, 4), XY(104, 4)});
    CHECK_EQ("quad count", CountSet(gpu, 100, 0, 8, 8), 16);
    for (int y = 0; y < 4; ++y)
        for (int x = 100; x < 104; ++x)
            CHECK_EQ("quad pixel", gpu.ReadVram(x, y), Gray(8));

    // Oversized: width 1024 is skipped, width 1023 is drawn.
    Send(gpu, {0xE1000000});
    Send(gpu, {0x20FFFFFF, XY(-512, 200), XY(512, 200), XY(0, 204)});
    CHECK_EQ("oversized", CountSet(gpu, 0, 200, 16, 4), 0);
    Send(gpu, {0x20FFFFFF, XY(-511, 200), XY(512, 200), XY(0, 204)});
    CHECK_EQ("1023 wide drawn", gpu.ReadVram(0, 201), 0x7FFF);
}

static void TestGouraud() {
    Ps1Gpu gpu;
    FullArea(gpu);
    // Red ramps 0 -> 248 along the top edge, green constant 128 marks drawn pixels.
    Send(gpu, {0x30008000, XY(0, 200), 0x0080F8, XY(8, 200), 0x008000, XY(0, 208)});
    CHECK_EQ("gouraud v0", gpu.ReadVram(0, 200), 0x0200);
    CHECK_EQ("gouraud mid", gpu.ReadVram(4, 200), 0x020F);  // 248*4/8 = 124 -> 15
    CHECK_EQ("gouraud 7/8", gpu.ReadVram(7, 200), 0x021B);  // 248*7/8 = 217 -> 27
    CHECK_EQ("gouraud v1 excluded", gpu.ReadVram(8, 200), 0);
    // Three distinct vertex colors: the included vertex keeps its exact color.
    Send(gpu, {0x300000FF, XY(20, 200), 0x00FF00, XY(28, 200), 0xFF0000, XY(20, 208)});
    CHECK_EQ("gouraud red vertex", gpu.ReadVram(20, 200), 0x001F);

    // Dithering (E1 bit 9) on gouraud: 0x40 + table offset, then >>3.
    Send(gpu, {0xE1000200});
    Send(gpu, {0x30404040, XY(0, 300), 0x404040, XY(8, 300), 0x404040, XY(0, 308)});
    CHECK_EQ("dither -4", gpu.ReadVram(0, 300), Gray(7));
    CHECK_EQ("dither +0", gpu.ReadVram(1, 300), Gray(8));
    CHECK_EQ("dither +3", gpu.ReadVram(2, 301), Gray(8));
    CHECK_EQ("dither -3", gpu.ReadVram(0, 302), Gray(7));
    // Flat untextured polygons are not dithered.
    Send(gpu, {0x20404040, XY(0, 312), XY(8, 312), XY(0, 320)});
    CHECK_EQ("flat no dither", gpu.ReadVram(0, 312), Gray(8));
}

static void TestTextures() {
    Ps1Gpu gpu;
    FullArea(gpu);
    const uint32_t clut = (480u << 6); // CLUT at (0,480)
    // CLUT: 16 entries 0x1000+i via CPU->VRAM.
    Send(gpu, {0xA0000000, XY(0, 480), XY(16, 1)});
    for (uint32_t k = 0; k < 8; ++k) gpu.WriteGP0((0x1000 + 2 * k) | ((0x1000 + 2 * k + 1) << 16));
    // 4-bit texture at page (640,0): row0 indices 0,1,2,3; row1 C,D,E,F.
    Send(gpu, {0xA0000000, XY(640, 0), XY(1, 2), 0x3210 | (0xFEDCu << 16)});

    Send(gpu, {0xE100000A}); // page x=640, 4-bit
    Send(gpu, {0x65000000, XY(100, 100), clut << 16, XY(4, 2)});
    for (int i = 0; i < 4; ++i) {
        CHECK_EQ("clut rect row0", gpu.ReadVram(100 + i, 100), 0x1000 + i);
        CHECK_EQ("clut rect row1", gpu.ReadVram(100 + i, 101), 0x100C + i);
    }

    // Raw textured quad: texpage comes from the command (E1 reset to 0 first).
    Send(gpu, {0xE1000000});
    Send(gpu, {0x2D000000, XY(200, 100), clut << 16, XY(204, 100), 4u | (0x000Au << 16),
               XY(200, 102), 0x0200, XY(204, 102), 0x0204});
    for (int i = 0; i < 4; ++i) {
        CHECK_EQ("clut quad row0", gpu.ReadVram(200 + i, 100), 0x1000 + i);
        CHECK_EQ("clut quad row1", gpu.ReadVram(200 + i, 101), 0x100C + i);
    }
    CHECK_EQ("texpage -> GPUSTAT", gpu.ReadGPUSTAT() & 0x1FF, 0x00A);

    // 15-bit texture modulation: texel 31 * color 0x40 / 128 -> 15; 0x80 is identity.
    gpu.WriteVram(640, 10, 0x7FFF);
    gpu.WriteVram(641, 10, 0x8000 | Gray(8));
    Send(gpu, {0xE100010A}); // 15-bit, page x=640
    Send(gpu, {0x64404040, XY(300, 100), 10u << 8, XY(1, 1)});
    CHECK_EQ("modulate half", gpu.ReadVram(300, 100), Gray(15));
    Send(gpu, {0x64808080, XY(301, 100), 10u << 8, XY(1, 1)});
    CHECK_EQ("modulate identity", gpu.ReadVram(301, 100), 0x7FFF);
    // Textured semi: texel without bit 15 is opaque, with bit 15 is blended (mode 1, bg 16).
    Send(gpu, {0x02808080, XY(304, 100), XY(16, 1)});
    Send(gpu, {0xE100012A}); // 15-bit, mode 1
    Send(gpu, {0x66808080, XY(304, 100), 10u << 8, XY(2, 1)});
    CHECK_EQ("tex semi opaque texel", gpu.ReadVram(304, 100), 0x7FFF);
    CHECK_EQ("tex semi stp texel", gpu.ReadVram(305, 100), 0x8000 | Gray(24));
    // Texel 0000h is transparent.
    gpu.WriteVram(642, 10, 0);
    Send(gpu, {0x65000000, XY(320, 100), (10u << 8) | 2, XY(1, 1)});
    CHECK_EQ("transparent texel", gpu.ReadVram(320, 100), 0);
}

static void TestSemiModes() {
    Ps1Gpu gpu;
    FullArea(gpu);
    Send(gpu, {0x02808080, XY(300, 0), XY(16, 1)}); // background 16 per channel
    const int want[4] = {12, 24, 8, 18};            // B/2+F/2, B+F, B-F, B+F/4 with F=8
    for (uint32_t m = 0; m < 4; ++m) {
        Send(gpu, {0xE1000000 | (m << 5)});
        Send(gpu, {0x62404040, XY(300 + m, 0), XY(1, 1)});
        CHECK_EQ("semi mode", gpu.ReadVram(300 + m, 0), Gray(want[m]));
    }
    CHECK_EQ("GPUSTAT semi bits", (gpu.ReadGPUSTAT() >> 5) & 3, 3);
}

static void TestClipOffsetMask() {
    Ps1Gpu gpu;
    FullArea(gpu);
    Send(gpu, {0xE3000000 | 10 | (10 << 10), 0xE4000000 | 13 | (13 << 10)});
    Send(gpu, {0x60FFFFFF, XY(0, 0), XY(32, 32)});
    CHECK_EQ("clip count", CountSet(gpu, 0, 0, 32, 32), 16);
    CHECK_EQ("clip (13,13)", gpu.ReadVram(13, 13), 0x7FFF);
    CHECK_EQ("clip (9,10)", gpu.ReadVram(9, 10), 0);

    FullArea(gpu);
    Send(gpu, {0xE5000000 | 5 | (5 << 11)});
    Send(gpu, {0x68FFFFFF, XY(1, 1)});
    CHECK_EQ("offset +5", gpu.ReadVram(6, 6), 0x7FFF);
    Send(gpu, {0xE5000000 | 0x7FF | (2 << 11)}); // x offset -1
    Send(gpu, {0x68FFFFFF, XY(3, 3)});
    CHECK_EQ("offset -1", gpu.ReadVram(2, 5), 0x7FFF);

    FullArea(gpu);
    Send(gpu, {0xE6000002}); // check mask
    gpu.WriteVram(50, 50, 0x8000);
    Send(gpu, {0x60FFFFFF, XY(50, 50), XY(2, 1)});
    CHECK_EQ("mask protected", gpu.ReadVram(50, 50), 0x8000);
    CHECK_EQ("mask unprotected", gpu.ReadVram(51, 50), 0x7FFF);
    Send(gpu, {0xE6000001}); // set mask
    Send(gpu, {0x68FFFFFF, XY(52, 50)});
    CHECK_EQ("mask set", gpu.ReadVram(52, 50), 0xFFFF);
    CHECK_EQ("GPUSTAT mask bits", (gpu.ReadGPUSTAT() >> 11) & 3, 1);
}

static void TestLines() {
    Ps1Gpu gpu;
    FullArea(gpu);
    Send(gpu, {0x40FFFFFF, XY(0, 20), XY(3, 23)});
    for (int i = 0; i < 4; ++i) CHECK_EQ("diag line", gpu.ReadVram(i, 20 + i), 0x7FFF);
    CHECK_EQ("diag count", CountSet(gpu, 0, 20, 8, 8), 4);
    Send(gpu, {0x40FFFFFF, XY(0, 30), XY(5, 30)});
    CHECK_EQ("hline count", CountSet(gpu, 0, 30, 16, 1), 6);

    // Polyline with terminator, then a dot proves the parser resynchronised.
    Send(gpu, {0x48FFFFFF, XY(0, 40), XY(3, 40), XY(3, 43), 0x55555555});
    Send(gpu, {0x680000F8, XY(10, 40)});
    for (int i = 0; i < 4; ++i) CHECK_EQ("poly seg0", gpu.ReadVram(i, 40), 0x7FFF);
    for (int i = 41; i < 44; ++i) CHECK_EQ("poly seg1", gpu.ReadVram(3, i), 0x7FFF);
    CHECK_EQ("poly count", CountSet(gpu, 0, 40, 8, 8), 7);
    CHECK_EQ("after terminator", gpu.ReadVram(10, 40), 0x001F);

    // Gouraud line: red -> blue, endpoints exact, middle 124 -> 15.
    Send(gpu, {0x500000F8, XY(0, 50), 0xF80000, XY(8, 50)});
    CHECK_EQ("gline start", gpu.ReadVram(0, 50), 0x001F);
    CHECK_EQ("gline end", gpu.ReadVram(8, 50), 0x7C00);
    CHECK_EQ("gline mid", gpu.ReadVram(4, 50), 0x3C0F);

    // Gouraud polyline: color words precede each vertex.
    Send(gpu, {0x58FFFFFF, XY(0, 70), 0xFFFFFF, XY(2, 70), 0xFFFFFF, XY(2, 72), 0x55555555});
    CHECK_EQ("gpoly count", CountSet(gpu, 0, 70, 8, 8), 5);

    // Semi-transparent line, mode 1 over background 16.
    Send(gpu, {0x02808080, XY(0, 60), XY(16, 1), 0xE1000020});
    Send(gpu, {0x42404040, XY(0, 60), XY(3, 60)});
    CHECK_EQ("semi line", gpu.ReadVram(2, 60), Gray(24));
}

static void TestSprites() {
    Ps1Gpu gpu;
    FullArea(gpu);
    Send(gpu, {0x70FFFFFF, XY(0, 0)});
    CHECK_EQ("8x8", CountSet(gpu, 0, 0, 32, 32), 64);
    Send(gpu, {0x78FFFFFF, XY(100, 0)});
    CHECK_EQ("16x16", CountSet(gpu, 100, 0, 32, 32), 256);
    Send(gpu, {0x68FFFFFF, XY(200, 0)});
    CHECK_EQ("1x1", CountSet(gpu, 200, 0, 8, 8), 1);
    Send(gpu, {0x60FFFFFF, XY(250, 0), XY(5, 3)});
    CHECK_EQ("5x3", CountSet(gpu, 250, 0, 16, 16), 15);

    for (int i = 0; i < 4; ++i) gpu.WriteVram(640 + i, 0, static_cast<uint16_t>(i + 1));
    Send(gpu, {0xE100010A}); // 15-bit page x=640
    Send(gpu, {0x65000000, XY(300, 1), 0, XY(4, 1)});
    Send(gpu, {0xE100110A}); // + X flip
    Send(gpu, {0x65000000, XY(300, 0), 3, XY(4, 1)});
    for (int i = 0; i < 4; ++i) {
        CHECK_EQ("sprite plain", gpu.ReadVram(300 + i, 1), i + 1);
        CHECK_EQ("sprite xflip", gpu.ReadVram(300 + i, 0), 4 - i);
    }
}

static void TestGpuRead() {
    Ps1Gpu gpu;
    Send(gpu, {0xA0000000, XY(500, 300), XY(3, 1), 0x56781234, 0x00009ABC});
    CHECK_EQ("stat27 idle", (gpu.ReadGPUSTAT() >> 27) & 1, 0);
    Send(gpu, {0xC0000000, XY(500, 300), XY(3, 1)});
    CHECK_EQ("stat27 ready", (gpu.ReadGPUSTAT() >> 27) & 1, 1);
    CHECK_EQ("gpuread w0", gpu.ReadGP0(), 0x56781234);
    CHECK_EQ("gpuread w1", gpu.ReadGP0() & 0xFFFF, 0x9ABC);
    CHECK_EQ("stat27 done", (gpu.ReadGPUSTAT() >> 27) & 1, 0);
    CHECK_EQ("gpuread latch", gpu.ReadGP0() & 0xFFFF, 0x9ABC);
    // Mirror opcode C1h behaves like C0h.
    Send(gpu, {0xC1000000, XY(501, 300), XY(2, 1)});
    CHECK_EQ("gpuread mirror", gpu.ReadGP0(), 0x9ABC5678);
    // E1h bits 0-10 mirror into GPUSTAT.
    Send(gpu, {0xE10002AA});
    CHECK_EQ("GPUSTAT E1", gpu.ReadGPUSTAT() & 0x7FF, 0x2AA);
    // GP1(10h) Get GPU Info latches E2-E5 / GPU type into GPUREAD; index 0 keeps the old value.
    Send(gpu, {0xE2012345, 0xE3000000 | 0x0400 | 0x10, 0xE4000000 | (239 << 10) | 319, 0xE5000000 | (0x7FF << 11) | 8});
    gpu.WriteGP1(0x10000002);
    CHECK_EQ("info E2", gpu.ReadGP0(), 0x12345);
    gpu.WriteGP1(0x10000003);
    CHECK_EQ("info E3", gpu.ReadGP0(), 0x0410);
    gpu.WriteGP1(0x10000004);
    CHECK_EQ("info E4", gpu.ReadGP0(), 0x03BD3F);
    gpu.WriteGP1(0x10000005);
    CHECK_EQ("info E5", gpu.ReadGP0(), 0x3FF808);
    gpu.WriteGP1(0x10000000);
    CHECK_EQ("info keep", gpu.ReadGP0(), 0x3FF808);
    gpu.WriteGP1(0x1F000007);
    CHECK_EQ("info type", gpu.ReadGP0(), 2);
}

// psx-spx GP1(00h): the GPU reset clears registers, not VRAM (P2 JP's ResetGraph(0) after its system
// texture upload left the menu cursor with no texture when the reset wiped VRAM).
static void TestGp1ResetKeepsVram() {
    Ps1Gpu gpu;
    Send(gpu, {0xA0000000, XY(960, 256), XY(2, 1), 0x22221111, 0xE1000123});
    gpu.WriteGP1(0x00000000);
    CHECK_EQ("gp1 reset vram", gpu.ReadVram(960, 256), 0x1111);
    CHECK_EQ("gp1 reset E1", gpu.ReadGPUSTAT() & 0x7FF, 0);
    gpu.Reset();
    CHECK_EQ("power-on vram", gpu.ReadVram(960, 256), 0);
}

// Widescreen 16:9 (squeeze 3/4), drawing area x 0..319 (centre 160). A primitive with 2+ GTE vertices is
// 3D and drawn as sent; 2D before the frame's first 3D (background) and full-width 2D too. Textured 2D
// right after 3D (a scene sprite) is squeezed around its own centre, other 2D (HUD) toward x=160.
static void TestWidescreen2D() {
    using personarm::Widescreen2D;
    Widescreen2D ws(3, 4);
    CHECK_EQ("ws 2D-only screen", ws.Wide(), 0);
    ws.NoteProjected(XY(10, 10));
    ws.NoteProjected(XY(50, 10));
    CHECK_EQ("ws wide", ws.Wide(), 1);
    CHECK_EQ("ws projected", ws.Projected(XY(10, 10)), 1);
    CHECK_EQ("ws other xy", ws.Projected(XY(11, 10)), 0);
    CHECK_EQ("ws -1 (11-bit)", ws.Projected(XY(-1, 0)), 0);
    ws.NoteProjected(XY(-1, 0));
    CHECK_EQ("ws -1 matches 7FF", ws.Projected(0x000007FF), 1);

    Ps1Gpu gpu;
    gpu.SetWidescreen2D(&ws);
    Send(gpu, {0x02FFFFFF, XY(640, 0), XY(64, 64)});  // white 15-bit texture at (640,0)
    Send(gpu, {0xE100010A, 0xE3000000, 0xE4000000 | 319 | (239 << 10), 0xE5000000});
    Send(gpu, {0x60FFFFFF, XY(0, 0), XY(40, 1)});     // background (no 3D yet): x 0..39 as sent
    CHECK_EQ("background rect", CountSet(gpu, 0, 0, 320, 1), 40);
    Send(gpu, {0x200000FF, XY(10, 10), XY(50, 10), XY(10, 50)});  // 3D, unchanged
    CHECK_EQ("3D tri", gpu.ReadVram(10, 10) != 0 && gpu.ReadVram(48, 11) != 0, 1);
    // Scene sprite right after it: textured x 100..140 around its centre 120 -> 105..135; a touching
    // second part (140..160) keeps the same centre -> 135..150.
    Send(gpu, {0x25000000, XY(100, 100), 0, XY(140, 100), 0x010A0000, XY(100, 140), 0});
    CHECK_EQ("sprite", gpu.ReadVram(104, 101) == 0 && gpu.ReadVram(105, 101) != 0 && gpu.ReadVram(133, 100) != 0, 1);
    CHECK_EQ("sprite right", gpu.ReadVram(135, 100), 0);
    Send(gpu, {0x65000000, XY(140, 150), 0, XY(20, 1)});
    CHECK_EQ("sprite part", CountSet(gpu, 0, 150, 320, 1), 15);
    CHECK_EQ("sprite part left", gpu.ReadVram(135, 150) != 0 && gpu.ReadVram(134, 150) == 0, 1);
    // A piece that does not touch the others (an arm 12 px away) is still the same character: same
    // centre 120, so 172..180 -> 159..165 (around its own centre it would stay at 173..179).
    Send(gpu, {0x65000000, XY(172, 152), 0, XY(8, 1)});
    CHECK_EQ("sprite arm", CountSet(gpu, 0, 152, 320, 1), 6);
    CHECK_EQ("sprite arm left", gpu.ReadVram(159, 152) != 0 && gpu.ReadVram(158, 152) == 0, 1);
    // An untextured primitive ends the scene run: HUD line 10..50 -> 47..77 (rounded down)
    Send(gpu, {0x40FFFFFF, XY(10, 220), XY(50, 220)});
    CHECK_EQ("HUD line", gpu.ReadVram(46, 220) == 0 && gpu.ReadVram(47, 220) != 0 && gpu.ReadVram(77, 220) != 0, 1);
    Send(gpu, {0x65000000, XY(10, 2), 0x00010000, XY(40, 1)});  // textured HUD rect 10..49 -> 47..76
    CHECK_EQ("HUD rect", CountSet(gpu, 0, 2, 320, 1), 30);
    CHECK_EQ("HUD rect left", gpu.ReadVram(47, 2) != 0 && gpu.ReadVram(46, 2) == 0, 1);
    CHECK_EQ("HUD rect stays white", gpu.ReadVram(60, 2), 0x7FFF);
    // A 12-texel glyph of 1-px stripes (white, transparent) drawn 9 px wide (100..111 -> 115..123): every
    // column shows up, weighted (nearest sampling dropped 3 of 12: 6 white pixels, red sum 186, not 139.5).
    Send(gpu, {0xA0000000, XY(640, 8), XY(12, 1), 0x00007FFF, 0x00007FFF, 0x00007FFF, 0x00007FFF, 0x00007FFF, 0x00007FFF});
    Send(gpu, {0x65000000, XY(100, 4), 0x00010800, XY(12, 1)});
    int red = 0;
    for (int x = 115; x <= 123; ++x) red += gpu.ReadVram(x, 4) & 0x1F;
    CHECK_EQ("squeezed glyph: 9 px", gpu.ReadVram(114, 4) == 0 && gpu.ReadVram(124, 4) == 0, 1);
    CHECK_EQ("squeezed glyph: no column lost", std::abs(red * 2 - 279) <= 9, 1);
    Send(gpu, {0x60FFFFFF, XY(0, 1), XY(320, 1)});    // full width (fade), unchanged
    CHECK_EQ("full-width rect", CountSet(gpu, 0, 1, 320, 1), 320);
    // (a state command ends the fade's overlay run) one GTE vertex only: chance, HUD
    Send(gpu, {0xE100010A, 0x200000FF, XY(10, 60), XY(50, 10), XY(10, 100)});
    CHECK_EQ("1-match tri", gpu.ReadVram(10, 61) == 0 && gpu.ReadVram(50, 61) != 0, 1);

    // Screen-anchored overlay (the corridor's darkening vignette): a semi-transparent piece touching the
    // right edge stays as drawn (spans the wide picture), and so does the untextured piece after it.
    Send(gpu, {0x2AFFFFFF, XY(280, 10), XY(320, 10), XY(280, 20), XY(320, 20)});
    CHECK_EQ("overlay edge piece", gpu.ReadVram(282, 12) != 0 && gpu.ReadVram(318, 12) != 0, 1);
    Send(gpu, {0x2AFFFFFF, XY(200, 30), XY(280, 30), XY(200, 40), XY(280, 40)});
    CHECK_EQ("overlay inner piece", gpu.ReadVram(202, 32) != 0 && gpu.ReadVram(270, 32) != 0, 1);
    // A state command ends the overlay run: the same quad is HUD again, 200..280 -> 190..250.
    Send(gpu, {0xE100010A, 0x28FFFFFF, XY(200, 50), XY(280, 50), XY(200, 60), XY(280, 60)});
    CHECK_EQ("HUD after overlay", gpu.ReadVram(195, 52) != 0 && gpu.ReadVram(260, 52) == 0, 1);

    // Anchor: a character's shadow is a GTE triangle fan centred on (240, 120); its sprite pieces are
    // squeezed around x=240: head 236..244 -> 237..243, arm 260..268 (16 px off, same character) -> 255..261.
    for (int32_t px : {240, 230, 250}) ws.NoteProjected(XY(px, px == 240 ? 120 : 125));
    ws.NoteProjected(XY(240, 130));
    Send(gpu, {0x20000040, XY(240, 120), XY(230, 125), XY(240, 130)});
    Send(gpu, {0x20000040, XY(240, 120), XY(240, 130), XY(250, 125)});
    Send(gpu, {0x65000000, XY(236, 100), 0, XY(8, 1)});
    CHECK_EQ("fan head", CountSet(gpu, 200, 100, 120, 1), 6);
    CHECK_EQ("fan head left", gpu.ReadVram(237, 100) != 0 && gpu.ReadVram(236, 100) == 0, 1);
    Send(gpu, {0x65000000, XY(260, 101), 0, XY(8, 1)});
    CHECK_EQ("fan arm", gpu.ReadVram(255, 101) != 0 && gpu.ReadVram(254, 101) == 0 && gpu.ReadVram(261, 101) == 0, 1);

    // Textured HUD rect 4 -> 3 px (x 157..159), box filtered at 1x: texels 1 2 3 4 give (1*3 + 2)/4,
    // (2*2 + 3*2)/4 and (3 + 4*3)/4 = 1, 3 (2.5 rounded up) and 4 (nearest sampling: 1, 2, 3, texel 4 lost).
    for (int i = 0; i < 4; ++i) gpu.WriteVram(640 + i, 0, static_cast<uint16_t>(i + 1));
    Send(gpu, {0xE100010A, 0x65000000, XY(156, 200), 0x00010000, XY(4, 1)});
    CHECK_EQ("tex rect 0", gpu.ReadVram(157, 200), 1);
    CHECK_EQ("tex rect 1", gpu.ReadVram(158, 200), 3);
    CHECK_EQ("tex rect 2", gpu.ReadVram(159, 200), 4);
    CHECK_EQ("tex rect end", gpu.ReadVram(160, 200), 0);

    // An offset alone (the battle menus' help line) stays in the frame: HUD, 100..139 -> 115..144
    Send(gpu, {0xE5000000 | 50, 0x60FFFFFF, XY(50, 6), XY(40, 1), 0xE5000000});
    CHECK_EQ("offset only: HUD", CountSet(gpu, 0, 6, 320, 1) == 30 && gpu.ReadVram(115, 6) != 0, 1);
    Send(gpu, {0xE3000000, 0x60FFFFFF, XY(0, 3), XY(40, 1)});  // new drawing env: background again
    CHECK_EQ("next frame background", CountSet(gpu, 0, 3, 320, 1), 40);
    // A slow frame (2 to kMaxStall VBlanks with nothing drawn) keeps the projections made before it; a longer gap,
    // or as many VBlanks with drawing, does not.
    for (int i = 0; i <= Widescreen2D::kMaxStall; ++i) ws.NextFrame();
    CHECK_EQ("ws slow frame", ws.Projected(XY(10, 10)), 1);
    ws.NextFrame();
    CHECK_EQ("ws stale", ws.Projected(XY(10, 10)), 0);
    for (int i = 0; i < 30; ++i) ws.NextFrame();
    CHECK_EQ("ws back to 4:3", ws.Wide(), 0);
}

// Widescreen scene sprites tell the draw listener their unrounded squeezed X, so a character's pieces (body, arm)
// keep one linear map at a higher internal resolution; HUD squeezes do not.
struct SqueezeSpy : personarm::GpuDrawListener {
    int calls = 0, exact = 0;
    float ex[4] = {};
    void OnGp0(const Ps1Gpu&, const uint32_t*, size_t) override {}
    void OnVramWrite(const Ps1Gpu&, uint32_t, uint32_t, uint32_t, uint32_t) override {}
    void OnSqueeze(const int32_t*, int n, const float* e, float) override {
        ++calls, exact = e != nullptr;
        for (int i = 0; e && i < n; ++i) ex[i] = e[i];
    }
};

static void TestSqueezeExact() {
    personarm::Widescreen2D ws(3, 4);
    ws.NoteProjected(XY(10, 10));
    ws.NoteProjected(XY(50, 10));
    Ps1Gpu gpu;
    SqueezeSpy spy;
    gpu.SetWidescreen2D(&ws);
    gpu.SetDrawListener(&spy);
    Send(gpu, {0xE100010A, 0xE3000000, 0xE4000000 | 319 | (239 << 10), 0xE5000000});
    Send(gpu, {0x200000FF, XY(10, 10), XY(50, 10), XY(10, 50)});  // 3D
    // Body 100..140 around 120 -> 105..135 exact; the arm rect 141..149 keeps centre 120: 135.75..141.75, not 135..141.
    Send(gpu, {0x25000000, XY(100, 100), 0, XY(140, 100), 0x010A0000, XY(100, 140), 0});
    CHECK_EQ("scene sprite exact", spy.exact && spy.ex[0] == 105.f && spy.ex[1] == 135.f, 1);
    Send(gpu, {0x65000000, XY(141, 150), 0, XY(8, 1)});
    CHECK_EQ("arm exact", spy.exact && spy.ex[0] == 135.75f && spy.ex[1] == 141.75f, 1);
    Send(gpu, {0x40FFFFFF, XY(10, 220), XY(50, 220)});            // untextured: HUD, no exact X
    Send(gpu, {0x60FFFFFF, XY(10, 2), XY(40, 1)});
    CHECK_EQ("HUD not exact", spy.calls >= 3 && !spy.exact, 1);
}

// Widescreen classifier rules on their own (drawing area 0..319): sticky per-texture HUD decision and the
// 4:3 safety net for a large translucent layer that is neither centred nor screen-anchored.
static void TestWidescreenRules() {
    using personarm::Widescreen2D;
    Widescreen2D ws(3, 4);
    const uint32_t p3d[3] = {XY(10, 10), XY(50, 10), XY(10, 50)};
    auto frame = [&] { ws.NextFrame(); for (uint32_t p : p3d) ws.NoteProjected(p); };
    frame();
    auto tri3d = [&] { int32_t x[3] = {10, 50, 10}, y[3] = {10, 10, 50}; ws.Squeeze2D(p3d, x, y, 3, 0, 319, false, false, 0); };
    auto rect = [&](int32_t lo, int32_t hi, bool textured, bool semi, uint32_t tex) {
        int32_t x[2] = {lo, hi}, y[2] = {100, 120};
        return ws.Squeeze2D(nullptr, x, y, 2, 0, 319, textured, semi, tex);
    };
    // A portrait texture first seen as HUD stays HUD (centre 160) when one frame draws it right after 3D;
    // after kStickyFrames frames of that it follows the stream (own centre 100).
    tri3d();
    ws.OtherCommand(false);
    CHECK_EQ("sticky first HUD", rect(80, 120, true, false, 7), 160);
    for (int i = 1; i < Widescreen2D::kStickyFrames; ++i) {
        frame();
        tri3d();
        CHECK_EQ("sticky keeps HUD", rect(80, 120, true, false, 7), 160);
    }
    frame();
    tri3d();
    CHECK_EQ("sticky flips", rect(80, 120, true, false, 7), 100);

    // IS battle: after the 3D the game draws into a texture (another drawing area), then returns to the 3D's
    // area for the HUD in the same frame: that HUD is squeezed. A new area, or the same one a frame later,
    // starts a new frame (2D before its 3D is background).
    tri3d();
    ws.OtherCommand(true, 0);
    CHECK_EQ("same area again: background", rect(100, 140, false, false, 0), Widescreen2D::kNone);
    tri3d();
    ws.OtherCommand(true, 896);
    CHECK_EQ("texture area: background", rect(100, 140, false, false, 0), Widescreen2D::kNone);
    tri3d();  // a chance match in the texture does not move the 3D's area
    ws.OtherCommand(true, 0);
    CHECK_EQ("back to the 3D area: HUD", rect(100, 140, false, false, 0), 160);
    // Battle prompt: a window clipped to 14..297 inside the 3D's area is HUD around the screen's centre, its box not
    // an overlay for filling the window; the other buffer (y 240) is no window. A 16-px cursor at the edge is HUD.
    frame();
    tri3d();
    ws.OtherCommand(true, 14 | 15 << 10);
    int32_t wx[2] = {14, 305}, wy[2] = {15, 32};
    CHECK_EQ("window box: HUD", ws.Squeeze2D(nullptr, wx, wy, 2, 14, 297, false, false, 0), 160);
    wx[0] = 14, wx[1] = 254;  // the layer that reveals the text grows from the left: no reason to show 4:3
    CHECK_EQ("window layer: HUD", ws.Squeeze2D(nullptr, wx, wy, 2, 14, 297, false, true, 0) == 160 && !ws.Fallback(), 1);
    ws.OtherCommand(true, 240 << 10);
    CHECK_EQ("other buffer: background", rect(100, 140, false, false, 0), Widescreen2D::kNone);
    tri3d();
    ws.OtherCommand(false);
    CHECK_EQ("menu cursor at the edge: HUD", rect(2, 18, true, false, 17), 160);
    ws.OtherCommand(true, 0);
    tri3d();
    frame();
    ws.OtherCommand(true, 0);
    CHECK_EQ("next frame: background", rect(100, 140, false, false, 0), Widescreen2D::kNone);
    // IS battle summon: a character drawn as background before the floor stays background when it is drawn
    // again over its shadow back in the 3D's area (not squeezed twice); a texture new there, or one already
    // used as HUD (the status panel), is HUD.
    tri3d();
    ws.OtherCommand(false);
    CHECK_EQ("panel as HUD", rect(40, 60, true, false, 13), 160);
    frame();
    ws.OtherCommand(true, 0);
    CHECK_EQ("character before the 3D: background", rect(40, 60, true, false, 11), Widescreen2D::kNone);
    CHECK_EQ("panel before the 3D: background", rect(40, 60, true, false, 13), Widescreen2D::kNone);
    const uint32_t f1[3] = {XY(50, 130), XY(40, 135), XY(60, 135)}, f2[3] = {XY(50, 130), XY(60, 135), XY(50, 140)};
    for (uint32_t p : f1) ws.NoteProjected(p);
    for (uint32_t p : f2) ws.NoteProjected(p);
    for (const uint32_t* f : {f1, f2}) {
        int32_t fx[3] = {int32_t(f[0] & 0x7FF), int32_t(f[1] & 0x7FF), int32_t(f[2] & 0x7FF)};
        int32_t fy[3] = {int32_t(f[0] >> 16), int32_t(f[1] >> 16), int32_t(f[2] >> 16)};
        ws.Squeeze2D(f, fx, fy, 3, 0, 319, false, false, 0);  // the shadow fan
    }
    ws.OtherCommand(true, 896);
    ws.OtherCommand(true, 0);
    CHECK_EQ("character back in the 3D area: background", rect(40, 60, true, false, 11), Widescreen2D::kNone);
    CHECK_EQ("panel back in the 3D area: HUD", rect(40, 60, true, false, 13), 160);
    CHECK_EQ("new texture back in the 3D area: HUD", rect(100, 140, true, false, 12), 160);
    // IS battle, characters drawn after the floor (scene sprites, own centre 220): the summon draws them after the
    // texture pass for a few seconds, and they stay scene sprites.
    frame();
    tri3d();
    CHECK_EQ("character after the 3D: scene", rect(210, 230, true, false, 14), 220);
    for (int i = 0; i < 2 * Widescreen2D::kStickyFrames; ++i) {
        frame();
        tri3d();
        ws.OtherCommand(true, 896);
        ws.OtherCommand(true, 0);
        CHECK_EQ("character during a summon: scene", rect(210, 230, true, false, 14), 220);
        CHECK_EQ("summon aura at the edge: HUD", rect(270, 318, true, true, 18), 160);
    }

    // IS dungeon compass: the ring right after the floor is a scene sprite (own centre 256) until an opaque
    // untextured marker is drawn inside it; from then on the ring's texture is HUD (screen centre 160).
    tri3d();
    CHECK_EQ("compass ring: scene", rect(221, 291, true, false, 9), 256);
    const uint32_t mxy[3] = {XY(256, 300), XY(252, 310), XY(259, 310)};
    int32_t mx[3] = {256, 252, 259}, my[3] = {104, 114, 114};
    CHECK_EQ("compass marker: HUD", ws.Squeeze2D(mxy, mx, my, 3, 0, 319, false, false, 0), 160);
    frame();
    tri3d();
    CHECK_EQ("compass ring: HUD", rect(221, 291, true, false, 9), 160);
    // A compass letter whose texture was HUD stays HUD when the compass turns it to the edge (it was
    // stretched with the overlays, up to 40 px off its ring); a new texture at the edge is still an overlay.
    ws.OtherCommand(false);
    CHECK_EQ("letter W: HUD", rect(270, 292, true, false, 15), 160);
    CHECK_EQ("letter W at the edge: HUD", rect(297, 319, true, false, 15), 160);
    CHECK_EQ("new texture at the edge: overlay", rect(297, 319, true, false, 16), Widescreen2D::kNone);

    // A GTE quad the game splits in four on the CPU (IS battles 26-29): each quarter has one GTE corner, its neighbours
    // are halfway to the other corners (rounded down): 3D. The same shape without the far corners is 2D.
    for (uint32_t p : {XY(-21, 60), XY(100, 63), XY(-20, 91), XY(101, 94)}) ws.NoteProjected(p);
    const uint32_t q1[4] = {XY(-21, 60), XY(39, 61), XY(-21, 75), XY(40, 77)}, q4[4] = {XY(40, 77), XY(100, 78), XY(40, 92), XY(101, 94)};
    const uint32_t q0[4] = {XY(10, 50), XY(30, 50), XY(10, 70), XY(30, 70)};
    CHECK_EQ("split quad: 3D", ws.Is3D(q1, 4, true) && ws.Is3D(q4, 4, true), 1);
    CHECK_EQ("one GTE corner: 2D", ws.Projected(q0[0]) && !ws.Is3D(q0, 4, true), 1);
    const uint32_t q2[4] = {XY(30, 50), XY(10, 50), XY(30, 70), XY(10, 50)};  // a corner sent twice (dungeon light circle)
    CHECK_EQ("one GTE corner twice: 2D", ws.Is3D(q2, 4, true), 0);
    // Two GTE corners by chance do not make a sprite 3D; an untextured quad with two (the black frame of the IS arenas) is.
    for (uint32_t p : {XY(236, 103), XY(212, 143)}) ws.NoteProjected(p);
    const uint32_t legs[4] = {XY(236, 103), XY(212, 103), XY(236, 143), XY(212, 143)};
    CHECK_EQ("sprite over two GTE points: 2D", ws.Is3D(legs, 4, true), 0);
    CHECK_EQ("untextured, two GTE corners: 3D", ws.Is3D(legs, 4, false), 1);

    // Battle backdrop: two bent tiles pan 0.3 px a frame, their corners in whole pixels. The drawn corners stay within
    // 3/4 px of their pixels' centres, move more evenly than them, and shared corners stay together; nothing after 3D.
    personarm::BackdropSmoother wall;
    float x[4], y[4], x2[4], y2[4], last = 0, hop = 0, apart = 0, far = 0;
    for (uint64_t frame = 1; frame <= 60; ++frame) {
        const int dx = int(float(frame) * 0.3f);
        const uint32_t a[4] = {XY(10 + dx, 20), XY(40 + dx, 22), XY(11 + dx, 50), XY(41 + dx, 52)};
        const uint32_t b[4] = {a[1], XY(70 + dx, 25), a[3], XY(71 + dx, 55)};
        CHECK_EQ("backdrop tiles", wall.Tile(a, 7, frame, x, y) && wall.Tile(b, 7, frame, x2, y2), 1);
        apart = std::max({apart, std::fabs(x[1] - x2[0]), std::fabs(y[1] - y2[0]), std::fabs(x[3] - x2[2])});
        far = std::max(far, std::fabs(x[0] - (float(10 + dx) + 0.5f)));
        if (frame > 30) hop = std::max(hop, std::fabs(x[0] - last));
        last = x[0];
    }
    CHECK_EQ("backdrop: no seam, near its pixels, even", apart == 0 && far <= 0.76f && hop < 0.6f, 1);
    wall.Note3D(61);
    CHECK_EQ("backdrop: not after the frame's first 3D", wall.Tile(legs, 7, 61, x, y), 0);

    // Safety net: a centred translucent box (dialogue window) is HUD; an off-centre translucent layer
    // 10..250 cannot be placed: fallback to 4:3 (nothing squeezed, GTE not widened), sticky for
    // kFallbackFrames frames after the last one.
    ws.OtherCommand(false);
    CHECK_EQ("centred box", rect(16, 306, false, true, 0), 160);
    CHECK_EQ("no fallback", ws.Fallback(), 0);
    CHECK_EQ("uncertain layer", rect(10, 250, false, true, 0), Widescreen2D::kNone);
    CHECK_EQ("fallback", ws.Fallback() && !ws.Wide(), 1);
    CHECK_EQ("fallback: HUD not squeezed", rect(100, 140, false, false, 0), Widescreen2D::kNone);
    for (int i = 1; i < Widescreen2D::kFallbackFrames; ++i) frame();
    CHECK_EQ("fallback sticky", ws.Fallback(), 1);
    frame();
    CHECK_EQ("fallback over", ws.Fallback() == 0 && ws.Wide(), 1);
}

// Running party (field, 16:9): the shadows of two characters are drawn first (GTE fans centred on x 100 and
// 130), then their sprites, each with its own palette pair. Bunched up, Ulala's pieces start 8 px after
// Maya's: they must still be squeezed around her own shadow (130), not Maya's (100). One character's two
// palettes side by side (CLUT 0x3E54 / 0x3E55) stay one character.
static void TestWidescreenParty() {
    using personarm::Widescreen2D;
    Widescreen2D ws(3, 4);
    ws.NextFrame();
    auto fan = [&](int32_t cx) {
        const uint32_t c = XY(cx, 150), a = XY(cx - 10, 155), b = XY(cx, 160), d = XY(cx + 10, 155);
        for (uint32_t p : {c, a, b, d}) ws.NoteProjected(p);
        const uint32_t t1[3] = {c, a, b}, t2[3] = {c, b, d};
        int32_t x1[3] = {cx, cx - 10, cx}, y1[3] = {150, 155, 160}, x2[3] = {cx, cx, cx + 10}, y2[3] = {150, 160, 155};
        ws.Squeeze2D(t1, x1, y1, 3, 0, 319, false, false, 0);
        ws.Squeeze2D(t2, x2, y2, 3, 0, 319, false, false, 0);
    };
    auto piece = [&](int32_t lo, int32_t hi, uint32_t clut) {
        int32_t x[4] = {lo, hi, lo, hi}, y[4] = {100, 100, 130, 130};
        return ws.Squeeze2D(nullptr, x, y, 4, 0, 319, true, false, 0x0005 | clut << 16);
    };
    fan(100);
    fan(130);
    CHECK_EQ("maya body", piece(90, 110, 0x3E14), 100);
    CHECK_EQ("maya arm", piece(104, 112, 0x3E14), 100);
    CHECK_EQ("ulala body (touching maya)", piece(120, 140, 0x3E54), 130);
    CHECK_EQ("ulala second palette", piece(118, 126, 0x3E55), 130);
    CHECK_EQ("ulala legs", piece(122, 138, 0x3E54), 130);
    // A corpse (no shadow) and its blood pool in another palette stay one: both around the corpse's centre.
    CHECK_EQ("corpse", piece(200, 240, 0x3F94), 220);
    CHECK_EQ("blood pool", piece(236, 260, 0x3E24), 220);
    // EP battle effects: a GP0 command before the characters does not make them HUD while they stand on their shadow;
    // a texture without one (a portrait first drawn after 3D) does become HUD.
    for (int i = 0; i < 2 * Widescreen2D::kStickyFrames; ++i) {
        ws.NextFrame();
        fan(100);
        ws.OtherCommand(false);
        CHECK_EQ("maya after a command", piece(90, 110, 0x3E14), 100);
        CHECK_EQ("no shadow after a command", piece(200, 240, 0x3F94), i < Widescreen2D::kStickyFrames - 1 ? 220 : 160);
    }
}

// Squeezed text keeps its shape as it moves: a glyph sliding 1 px at a time (also across the centre) is
// always drawn the same width with keep_width; squeezing each edge gave 17 px -> 12 or 13. Per-vertex
// squeeze rounds down (no piece across the centre a pixel narrower) and moves monotonically.
static void TestWidescreenKeepWidth() {
    using personarm::Widescreen2D;
    int bad = 0, edge_widths = 0, steps_back = 0;
    for (const auto [num, den] : {std::pair{3, 4}, std::pair{4, 7}}) {
        bool seen[64] = {};
        for (int32_t lo = 100; lo < 220; ++lo) {
            int32_t k[4] = {lo, lo + 17, lo, lo + 17}, e[2] = {lo, lo + 17}, p[1] = {lo + 1}, q[1] = {lo};
            Widescreen2D::SqueezeX(k, 4, 160, num, den, true);
            Widescreen2D::SqueezeX(e, 2, 160, num, den, false);
            Widescreen2D::SqueezeX(p, 1, 160, num, den, false);
            Widescreen2D::SqueezeX(q, 1, 160, num, den, false);
            bad += k[1] - k[0] != (34 * num + den) / (2 * den) || k[2] != k[0] || k[3] != k[1] || k[0] != q[0];
            seen[e[1] - e[0]] = true;
            steps_back += p[0] < q[0] || p[0] > q[0] + 1;
        }
        for (bool s : seen) edge_widths += s;
    }
    CHECK_EQ("keep_width: same width everywhere, left edge squeezed", bad, 0);
    CHECK_EQ("per edge: widths vary with the place (2 per factor)", edge_widths, 4);
    CHECK_EQ("per vertex: monotonic, at most 1 px per px", steps_back, 0);
    int32_t c[2] = {158, 162};  // 4 px across the centre: 3 px (truncation toward 160 gave 2)
    Widescreen2D::SqueezeX(c, 2, 160, 3, 4, false);
    CHECK_EQ("across the centre", c[1] - c[0], 3);
}

// video.widescreen_edges: which pixels are void (never drawn since the clear), and the glow layer made from them.
static void TestEdgeGlow() {
    Ps1Gpu gpu;
    gpu.TrackDrawn();
    FullArea(gpu);
    std::vector<uint32_t> out;
    const auto glow = [&] { return personarm::EdgeGlow(gpu.GetVram(), gpu.GetDrawn(), 0, 0, 320, 240, 3, 4, out); };
    const auto at = [&](int x, int y) { return out[size_t(y) * 320 + x] & 0xFFFFFF; };
    CHECK_EQ("unknown VRAM: no void", glow(), false);
    Send(gpu, {0x02000000, XY(0, 0), XY(320, 240)});              // clear to black
    Send(gpu, {0x60808080, XY(40, 0), XY(260, 240)});             // the set: grey, ends at x 40 and 300
    Send(gpu, {0x60000000, XY(300, 200), XY(20, 40)});            // deliberate black drawn beside it
    const std::vector<uint16_t> before = gpu.GetVram();
    CHECK_EQ("void at the sides", glow(), true);
    CHECK_EQ("VRAM untouched", gpu.GetVram() == before, true);
    CHECK_EQ("beside the set: lit, dimmer than it", at(36, 100) > 0x202020 && at(36, 100) < 0x606060, true);
    CHECK_EQ("fades away from the set", (at(0, 100) & 0xFF) < (at(36, 100) & 0xFF) / 2, true);
    CHECK_EQ("the set itself", at(60, 100), 0);
    CHECK_EQ("drawn black is not void", at(310, 220), 0);
    Send(gpu, {0x60808080, XY(0, 0), XY(320, 240), 0x02000000, XY(16, 100), XY(16, 1)});  // a crack in a full picture
    CHECK_EQ("a crack is not an edge", glow() && at(20, 100) > 0, false);
    Send(gpu, {0x02000000, XY(0, 0), XY(320, 240), 0x60808080, XY(40, 0), XY(260, 240)});
    // A fade / tint over everything (blended) does not fill the void.
    Send(gpu, {0xE1000020, 0x62080808, XY(0, 0), XY(320, 240)});
    CHECK_EQ("a tint leaves the void", glow() && at(36, 100) > 0, true);
    Send(gpu, {0x02000000, XY(0, 0), XY(320, 240), 0x60808080, XY(0, 0), XY(140, 240), 0x60808080, XY(180, 0), XY(140, 240)});
    CHECK_EQ("void in the middle of the 4:3 view stays black", glow(), false);
    Send(gpu, {0x02400000, XY(0, 0), XY(320, 240)});
    CHECK_EQ("a coloured clear is a backdrop", glow(), false);
    // Widescreen HUD (a portrait) changes nothing in the void it does not cover.
    personarm::Widescreen2D ws(3, 4);
    gpu.SetWidescreen2D(&ws);
    Send(gpu, {0x02000000, XY(0, 0), XY(320, 240), 0xE4000000 | 319 | (239 << 10)});
    for (uint32_t v : {XY(40, 0), XY(300, 0), XY(40, 239)}) ws.NoteProjected(v);
    Send(gpu, {0x20808080, XY(40, 0), XY(300, 0), XY(40, 239)});  // a 3D triangle
    CHECK_EQ("3D set", glow(), true);
    const std::vector<uint32_t> set = out;
    Send(gpu, {0xE1000000, 0x600000FF, XY(240, 120), XY(60, 60)});  // squeezed HUD over the void and the set
    CHECK_EQ("HUD drawn", gpu.ReadVram(225, 130), 0x1F);
    CHECK_EQ("HUD over void", gpu.GetDrawn()[130 * 1024 + 225], Ps1Gpu::kDrawnHud);
    CHECK_EQ("HUD does not light the void", glow() && at(300, 130) == (set[130 * 320 + 300] & 0xFFFFFF) && at(290, 60) == (set[60 * 320 + 290] & 0xFFFFFF), true);
}

// A battle menu window held as a picture (Ps1Gpu::HeldWindow): the game copies its 4:3 place from the frame below the
// frame buffers and draws that as a 15-bit sprite. In widescreen the window must come back exactly as it was, whole.
static void TestHeldWindow() {
    Ps1Gpu gpu;
    personarm::Widescreen2D ws(3, 4);
    gpu.SetWidescreen2D(&ws);
    const auto frame = [&](bool held) {
        Send(gpu, {0x02000000, XY(0, 0), XY(320, 240), 0xE3000000, 0xE4000000 | 319 | (239 << 10), 0xE5000000});
        for (uint32_t v : {XY(40, 0), XY(300, 0), XY(40, 239)}) ws.NoteProjected(v);
        Send(gpu, {0x20808080, XY(40, 0), XY(300, 0), XY(40, 239)});
        if (held) Send(gpu, {0xE1000000 | 0x110, 0x64808080, XY(14, 34), 40 << 8, XY(76, 20)});
        else Send(gpu, {0xE1000000, 0x60F80000, XY(14, 34), XY(70, 20), 0x600000F8, XY(84, 34), XY(6, 20)});  // a window, its right edge red
    };
    frame(false);
    std::vector<uint16_t> row;
    for (int x = 0; x < 320; ++x) row.push_back(gpu.ReadVram(uint32_t(x), 40));
    Send(gpu, {0x80000000, XY(14, 34), XY(0, 296), XY(76, 20)});
    frame(true);
    int same = 0, red = 0;
    for (int x = 0; x < 320; ++x) same += gpu.ReadVram(uint32_t(x), 40) == row[size_t(x)], red += row[size_t(x)] == 0x1F;
    CHECK_EQ("held window: as drawn", same, 320);
    CHECK_EQ("held window: its right edge was there", red > 0, 1);
    Send(gpu, {0xA0000000, XY(0, 296), XY(2, 1), 0x7FFF7FFF});  // something else is uploaded there: an ordinary sprite again
    frame(true);
    CHECK_EQ("held window: over", gpu.ReadVram(50, 34), 0x7FFF);
}

int main() {
    TestHeldWindow();
    TestEdgeGlow();
    TestWidescreenKeepWidth();
    TestWidescreen2D();
    TestSqueezeExact();
    TestWidescreenRules();
    TestWidescreenParty();
    TestFillRule();
    TestGouraud();
    TestTextures();
    TestSemiModes();
    TestClipOffsetMask();
    TestLines();
    TestSprites();
    TestGpuRead();
    TestGp1ResetKeepsVram();
    std::printf("GPU rasterizer: %d/%d checks passed\n", g_checks - g_failures, g_checks);
    return g_failures == 0 ? 0 : 1;
}
