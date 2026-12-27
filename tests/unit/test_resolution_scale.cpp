// Internal resolution (Ps1Gpu::SetResolutionScale): the scaled mirror against independent expectations
// for simple shapes, and the 1x VRAM / GPUREAD / GPUSTAT the game sees unchanged by any scale.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "host/host_logic.h"
#include "rendering/ps1_gpu.h"

using personarm::Ps1Gpu;

static uint32_t XY(int32_t x, int32_t y) { return (uint32_t(x) & 0xFFFF) | uint32_t(y) << 16; }
static void Send(Ps1Gpu& g, const std::vector<uint32_t>& w) {
    for (uint32_t x : w) g.WriteGP0(x);
}
static uint16_t Hi(const Ps1Gpu& g, uint32_t x, uint32_t y) {
    return g.GetScaledVram()[size_t(y) * 1024 * g.GetResolutionScale() + x];
}

// Full-VRAM drawing area, zero offset, E1 = 0.
static const std::vector<uint32_t> kSetup = {0xE3000000, 0xE4000000 | 1023 | (511 << 10), 0xE5000000, 0xE1000000};

// Every scaled pixel equals the 1x pixel it covers.
static bool IsNearestUpscale(const Ps1Gpu& g) {
    const uint32_t s = g.GetResolutionScale();
    for (uint32_t y = 0; y < 512 * s; ++y)
        for (uint32_t x = 0; x < 1024 * s; ++x)
            if (Hi(g, x, y) != g.ReadVram(x / s, y / s)) return false;
    return true;
}

static void TestFlatTriangleEdges() {
    // Right triangle (10,20) + legs of 8 px, red. Samples at integer points, top-left rule: the
    // hypotenuse (a right/bottom edge) is excluded, so 1x covers x'+y' < 8 (36 px) and 2x covers
    // X'+Y' < 16 on the 2x grid (136 px).
    const std::vector<uint32_t> tri = {0x200000F8, XY(10, 20), XY(18, 20), XY(10, 28)};
    Ps1Gpu a, b;
    b.SetResolutionScale(2);
    Send(a, kSetup), Send(a, tri);
    Send(b, kSetup), Send(b, tri);
    assert(a.GetVram() == b.GetVram());
    uint32_t n1 = 0, n2 = 0;
    for (uint32_t y = 0; y < 512; ++y)
        for (uint32_t x = 0; x < 1024; ++x) {
            const bool in = x >= 10 && y >= 20 && (x - 10) + (y - 20) < 8;
            assert((a.ReadVram(x, y) == 0x001F) == in);
            n1 += in;
        }
    for (uint32_t y = 0; y < 1024; ++y)
        for (uint32_t x = 0; x < 2048; ++x) {
            const bool in = x >= 20 && y >= 40 && (x - 20) + (y - 40) < 16;
            assert((Hi(b, x, y) == 0x001F) == in);
            n2 += in;
        }
    assert(n1 == 36 && n2 == 136);
}

static void TestAxisAlignedShapesUpscaleExactly() {
    // Flat quad, gouraud rectangle-ish quad without dithering, textured rectangle (15-bit texels uploaded
    // with A0h), fill, VRAM copy: at 3x the scaled VRAM is exactly the nearest upscale of 1x.
    Ps1Gpu g;
    g.SetResolutionScale(3);
    Send(g, kSetup);
    Send(g, {0x28001F00, XY(4, 4), XY(20, 4), XY(4, 12), XY(20, 12)});        // flat quad
    Send(g, {0x02FF0000, XY(100, 100), XY(16, 4)});                              // fill
    Send(g, {0xA0000000, XY(512, 0), XY(4, 2), 0x7C1F03E0, 0x00011234, 0x55554321, 0x0F0F7FFF});
    Send(g, {0xE1000000 | 8 | (2 << 7)});                                         // texpage x=512, 15-bit
    Send(g, {0x65808080, XY(40, 40), 0x00000000, XY(4, 2)});                      // raw textured rect
    Send(g, {0x80000000, XY(40, 40), XY(60, 60), XY(4, 2)});                      // VRAM copy
    assert(IsNearestUpscale(g));
}

static void TestGameSeesTheSame() {
    // A mixed list (gouraud dithered triangle, semi-transparent quad, polyline, flipped textured rect,
    // mask bit) must leave the 1x VRAM, GPUSTAT and a C0h readback identical at every scale.
    std::vector<uint32_t> cmds = kSetup;
    const std::vector<uint32_t> more = {
        0xA0000000, XY(512, 0), XY(4, 2), 0x7C1F03E0, 0x80011234, 0x55554321, 0x0F0F7FFF,
        0xE1000200 | 8 | (2 << 7),                                                       // dither on
        0x300000FF, XY(0, 0), 0x0000FF00, XY(60, 5), 0x00FF0000, XY(15, 50),            // gouraud tri
        0x2A404040, XY(10, 10), XY(50, 12), XY(8, 40), XY(52, 44),                      // semi quad
        0x34808080, XY(80, 0), 0x00000000, 0x00404040, XY(150, 20), 0x01080003, 0x00FF8080, XY(90, 60), 0x00000103,  // tex gouraud tri
        0x4800FFFF, XY(0, 60), XY(30, 70), XY(5, 90), 0x55555555,                       // polyline
        0xE1000000 | 8 | (2 << 7) | (1 << 12) | (1 << 13), 0x64808080, XY(70, 70), 0x00000301, XY(4, 2),
        0xE6000003, 0x60FFFFFF, XY(0, 0), XY(30, 30),                                   // mask set+check
        0xC0000000, XY(0, 0), XY(64, 64)};
    cmds.insert(cmds.end(), more.begin(), more.end());
    Ps1Gpu ref;
    Send(ref, cmds);
    const uint32_t ref_stat = ref.ReadGPUSTAT();
    std::vector<uint32_t> ref_read;
    for (int i = 0; i < 64 * 64 / 2; ++i) ref_read.push_back(ref.ReadGP0());
    for (uint32_t s = 1; s <= 4; ++s) {
        Ps1Gpu g;
        g.SetResolutionScale(s);
        assert(g.GetResolutionScale() == s && g.GetScaledVram().size() == (s > 1 ? 1024u * 512 * s * s : 0u));
        Send(g, cmds);
        assert(g.GetVram() == ref.GetVram());
        assert(g.ReadGPUSTAT() == ref_stat);
        for (uint32_t w : ref_read) assert(g.ReadGP0() == w);
        if (s == 1) continue;
        assert(Hi(g, 2 * s, 2 * s) & 0x8000);  // mask bit written on the scaled target too
        // Every s x s block corner samples where the 1x raster did: same pixel (shading, texel, blend).
        for (uint32_t y = 0; y < 512; ++y)
            for (uint32_t x = 0; x < 1024; ++x) assert(Hi(g, x * s, y * s) == g.ReadVram(x, y));
    }
}

static void TestHostDisplay() {
    Ps1Gpu g;
    g.SetResolutionScale(2);
    Send(g, kSetup);
    Send(g, {0x200000F8, XY(0, 0), XY(4, 0), XY(0, 4)});
    std::vector<uint32_t> out;
    personarm::host::DisplayToRgba(g.GetScaledVram(), 0, 0, 4, 4, false, out, 2);
    assert(out.size() == 64);
    assert(out[0] == 0xFF0000F8u && out[7] == 0xFF0000F8u);   // row 0: X < 8
    assert(out[8 + 6] == 0xFF0000F8u && out[8 + 7] == 0xFF000000u);  // row 1: X < 7

    personarm::host::HostOptions o;
    const char* ok[] = {"x", "d.cue", "--resolution-scale", "4"};
    assert(personarm::host::ParseHostArgs(4, ok, o) && o.resolution_scale == 4);
    const char* dflt[] = {"x", "d.cue"};
    assert(personarm::host::ParseHostArgs(2, dflt, o) && o.resolution_scale == 1);
    const char* bad[] = {"x", "d.cue", "--renderer", "software", "--resolution-scale", "5"};
    assert(!personarm::host::ParseHostArgs(6, bad, o));
    const char* interp[] = {"x", "d.cue", "--renderer", "software", "--resolution-scale", "2", "--interp", "120"};
    assert(!personarm::host::ParseHostArgs(8, interp, o));
}

// A sprite quad's far UV (its last texel + 1) lies on the excluded right/bottom edge: the 1x raster never
// samples it, so no fine pixel may either (it drew the next sprite cell's row as a thin line under feet
// and letters). 17x17 15bpp texture at (640, 0): red, column 0 green, column and row 16 white.
static void TestScaledSpriteStaysInItsCell() {
    const uint16_t kRed = 0x001F, kGreen = 0x03E0, kWhite = 0x7FFF;
    std::vector<uint16_t> tex;
    for (int y = 0; y < 17; ++y)
        for (int x = 0; x < 17; ++x) tex.push_back(x == 16 || y == 16 ? kWhite : x == 0 ? kGreen : kRed);
    tex.push_back(0);
    std::vector<uint32_t> up = {0xA0000000, XY(640, 0), XY(17, 17)};
    for (size_t i = 0; i < tex.size(); i += 2) up.push_back(tex[i] | uint32_t(tex[i + 1]) << 16);
    for (uint32_t s : {2u, 4u, 5u}) {
        for (bool mirrored : {false, true}) {
            Ps1Gpu g;
            g.SetResolutionScale(s);
            Send(g, kSetup), Send(g, up);
            const uint32_t l = mirrored ? 16 : 0, r = mirrored ? 0 : 16, tp = 0x10Au << 16;  // texpage x 640, 15bpp
            Send(g, {0x2D808080, XY(100, 100), l, XY(116, 100), r | tp, XY(100, 116), l | 16 << 8, XY(116, 116), r | 16 << 8});
            for (uint32_t y = 100 * s; y < 116 * s; ++y)
                for (uint32_t x = 100 * s; x < 116 * s; ++x) {
                    const uint16_t c = Hi(g, x, y);
                    assert(c != kWhite || (mirrored && x < 101 * s));  // mirrored: 1x samples u 16 .. 1
                    assert(c != kGreen || !mirrored);
                }
            assert(g.ReadVram(100, 115) == (mirrored ? kWhite : kGreen) && g.ReadVram(115, 115) == kRed);
        }
    }
    int32_t lim[4];
    const int32_t x[4] = {0, 16, 0, 16}, y[4] = {0, 0, 16, 16}, u[4] = {16, 0, 16, 0}, v[4] = {0, 0, 16, 16};
    Ps1Gpu::UvLimits(x, y, u, v, 4, lim);
    assert(lim[0] == 1 && lim[1] == 16 && lim[2] == 0 && lim[3] == 15);
    const int32_t wide[4] = {0, 60, 0, 60}, tall[4] = {0, 0, 60, 60}, su[4] = {0, 3, 0, 3}, sv[4] = {5, 5, 9, 9};
    Ps1Gpu::UvLimits(wide, tall, su, sv, 4, lim);  // stretched: the 1x raster rounds up to the far texel
    assert(lim[0] == 0 && lim[1] == 3 && lim[2] == 5 && lim[3] == 9);
}

static void TestFineDither() {
    // A dithered flat-grey gouraud quad at 4x: each block corner as 1x (TestGameSeesTheSame), and the pattern inside a
    // block is fine (block + offset), not one value per block (a coarse grid the scene slides under).
    Ps1Gpu g;
    g.SetResolutionScale(4);
    Send(g, kSetup);
    Send(g, {0xE1000200, 0x38828282, XY(0, 0), 0x00828282, XY(32, 0), 0x00828282, XY(0, 32), 0x00828282, XY(32, 32)});
    int differ = 0;
    for (uint32_t by = 1; by < 6; ++by)
        for (uint32_t bx = 1; bx < 6; ++bx) {
            assert(Hi(g, bx * 4, by * 4) == g.ReadVram(bx, by));
            for (uint32_t k = 1; k < 16; ++k) differ += Hi(g, bx * 4 + k % 4, by * 4 + k / 4) != Hi(g, bx * 4, by * 4);
        }
    assert(differ > 0);
}

// Texture filtering (SetTextureFilter): a textured 3D polygon (here by the command log's 3D tag, as a replay sees it)
// is sampled smooth in the scaled picture: neighbouring texels mix, a transparent texel neither darkens nor widens the
// edge past half a texel, and kFilterMip averages a minified texture. 2D (no tag) and the 1x VRAM stay as they were.
static void TestTextureFilter() {
    auto draw = [](Ps1Gpu& g, int mode, uint32_t s) {
        g.SetResolutionScale(s);
        g.SetTextureFilter(mode, nullptr);
        Send(g, kSetup);
        // texels at (512, 0): rows 0-2 = red, blue, transparent, transparent (15-bit)
        Send(g, {0xA0000000, XY(512, 0), XY(4, 3), 0x7C00001F, 0, 0x7C00001F, 0, 0x7C00001F, 0});
        // 16x16 checkerboard red / blue at (520, 0): u 8..23
        Send(g, {0xA0000000, XY(520, 0), XY(16, 16)});
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; x += 2) g.WriteGP0((y & 1) ? 0x001F7C00u : 0x7C00001Fu);
        const std::vector<uint32_t> quad = {0x2D808080, XY(0, 0), 0, XY(32, 0), 0x01080004, XY(0, 8), 2 << 8, XY(32, 8), 4 | 2 << 8};
        g.WriteGP0(Ps1Gpu::kLog3D), Send(g, quad);  // 3D
        std::vector<uint32_t> sprite = quad;         // the same quad 40 px lower, untagged: 2D
        for (size_t i = 1; i < sprite.size(); i += 2) sprite[i] += 40u << 16;
        Send(g, sprite);
        // the checkerboard, 16 texels into 2 px (2 per fine pixel)
        g.WriteGP0(Ps1Gpu::kLog3D), Send(g, {0x2D808080, XY(100, 100), 8, XY(102, 100), 0x01080018, XY(100, 102), 8 | 16 << 8, XY(102, 102), 24 | 16 << 8});
    };
    Ps1Gpu plain, smooth, mip, mip1;
    draw(plain, Ps1Gpu::kFilterOff, 4), draw(smooth, Ps1Gpu::kFilterSmooth, 4), draw(mip, Ps1Gpu::kFilterMip, 4), draw(mip1, Ps1Gpu::kFilterMip, 1);
    assert(plain.GetVram() == smooth.GetVram() && plain.GetVram() == mip.GetVram() && plain.GetVram() == mip1.GetVram());
    const auto r = [](uint16_t p) { return p & 31; };
    const auto b = [](uint16_t p) { return (p >> 10) & 31; };
    // Fine x X samples texel X / 32 (texel centres at X = 0, 32, 64). Red / blue halfway: mixed when smooth.
    assert(Hi(plain, 16, 8) == 0x7C00 && r(Hi(smooth, 16, 8)) >= 14 && b(Hi(smooth, 16, 8)) >= 14);
    assert(Hi(smooth, 0, 8) == 0x001F && Hi(smooth, 32, 8) == 0x7C00);
    // Blue / transparent: blue at full strength up to under half a texel past the centre, nothing beyond.
    assert(Hi(plain, 47, 8) == 0x7C00 && Hi(plain, 48, 8) == 0);
    assert(Hi(smooth, 45, 8) == 0x7C00 && Hi(smooth, 52, 8) == 0);
    // 2D: nearest.
    for (uint32_t x = 0; x < 128; ++x) assert(Hi(smooth, x, 168) == Hi(plain, x, 168));
    // Minified checkerboard: nearest picks one colour, mip mixes both (inside the texel limits' clamp).
    for (uint32_t y = 401; y < 404; ++y)
        for (uint32_t x = 401; x < 404; ++x) {
            const uint16_t p = Hi(plain, x, y), m = Hi(mip, x, y);
            assert((p == 0x001F || p == 0x7C00) && r(m) >= 8 && b(m) >= 8);
        }
    std::printf("  texture filter ok\n");
}

int main() {
    TestFlatTriangleEdges();
    TestFineDither();
    TestAxisAlignedShapesUpscaleExactly();
    TestGameSeesTheSame();
    TestHostDisplay();
    TestScaledSpriteStaysInItsCell();
    TestTextureFilter();
    std::printf("resolution scale: all tests passed\n");
    return 0;
}
