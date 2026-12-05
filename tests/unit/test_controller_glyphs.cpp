// Controller glyphs: GlyphSpotter finds icon sprites through the real GPU (synthetic textures, no game data).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <vector>
#include "rendering/controller_glyphs.h"
#include "rendering/ps1_gpu.h"

using namespace personarm;

static int g_failures = 0;
#define CHECK(cond)                                                                \
    do {                                                                           \
        if (!(cond)) { ++g_failures; std::printf("  FAIL line %d: %s\n", __LINE__, #cond); } \
    } while (0)

static void Send(Ps1Gpu& gpu, std::initializer_list<uint32_t> words) { for (uint32_t w : words) gpu.WriteGP0(w); }
static uint32_t XY(int x, int y) { return (uint32_t(x) & 0xFFFF) | (uint32_t(y) << 16); }

int main() {
    Ps1Gpu gpu;
    GlyphSpotter spot;
    gpu.SetGlyphSpotter(&spot);
    Send(gpu, {0xE3000000, 0xE4000000 | 1023 | (511 << 10), 0xE5000000});
    // A 16x16 4-bit "icon" at VRAM 640,0 (texpage 10 = x 640, 4-bit), two 16-colour CLUTs at rows 500 / 501.
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 4; ++x) gpu.WriteVram(640 + x, y, uint16_t(0x1111 * ((x + y) % 15 + 1)));
    for (int i = 0; i < 16; ++i) gpu.WriteVram(i, 500, uint16_t(i ? 0x0421 * (i + 1) : 0)), gpu.WriteVram(i, 501, uint16_t(i ? 0x7C00 | i : 0));
    const uint32_t h = GlyphSpotter::TexelHash(gpu.GetVram(), 10, 0, 0, 16, 16);
    CHECK(spot.Lookup(h) == PadIcon::Count);
    spot.AddIcon(h, PadIcon::Circle, 16, 16);
    CHECK(spot.Lookup(h) == PadIcon::Circle);

    GpuDisplayArea d;  // 320x240 at 0,0
    const uint32_t clut0 = uint32_t(500 << 6) << 16, clut1 = uint32_t(501 << 6) << 16;
    Send(gpu, {0xE100000A, 0x65808080, XY(40, 50), clut0, XY(16, 16)});  // sprite: the icon at 40,50
    std::vector<GlyphSpotter::Hit> v = spot.Visible(gpu.GetVram(), d);
    CHECK(v.size() == 1 && v[0].x == 40 && v[0].y == 50 && v[0].w == 16 && v[0].h == 16 && v[0].icon == PadIcon::Circle);
    // Another palette is the same icon (the hash reads CLUT indices); a different texel rect is not.
    Send(gpu, {0x65808080, XY(100, 50), clut1, XY(16, 16)});
    Send(gpu, {0x65808080, XY(140, 50), clut0 | 4, XY(16, 16)});
    v = spot.Visible(gpu.GetVram(), d);
    CHECK(v.size() == 2);
    // Outside the display area (the other buffer): kept, not visible.
    Send(gpu, {0x65808080, XY(40, 300), clut0, XY(16, 16)});
    CHECK(spot.Visible(gpu.GetVram(), d).size() == 2);
    d.y = 256;
    v = spot.Visible(gpu.GetVram(), d);
    CHECK(v.size() == 1 && v[0].y == 300);
    d.y = 0;
    // A fill over the first icon erases it; a draw over part of the second one too; the third stays.
    Send(gpu, {0x02000000, XY(32, 48), XY(32, 32)});
    Send(gpu, {0x60FFFFFF, XY(108, 58), XY(2, 2)});
    v = spot.Visible(gpu.GetVram(), d);
    CHECK(v.empty());
    // Drawn again in the same place: one hit, not two. A quad drawn like a sprite counts too, a stretched one not.
    Send(gpu, {0x65808080, XY(40, 50), clut0, XY(16, 16)});
    Send(gpu, {0x65808080, XY(40, 50), clut0, XY(16, 16)});
    Send(gpu, {0x2C808080, XY(200, 100), clut0, XY(216, 100), (10u << 16) | 16, XY(200, 116), 16u << 8, XY(216, 116), (16u << 8) | 16});
    Send(gpu, {0x2C808080, XY(250, 100), clut0, XY(282, 100), (10u << 16) | 16, XY(250, 132), 16u << 8, XY(282, 132), (16u << 8) | 16});
    v = spot.Visible(gpu.GetVram(), d);
    CHECK(v.size() == 2 && v[1].x == 200 && v[1].w == 16);
    // A sprite of another size is no icon.
    Send(gpu, {0xE100000A, 0x65808080, XY(10, 10), clut0, XY(12, 12)});
    CHECK(spot.Visible(gpu.GetVram(), d).size() == 2);
    if (g_failures) { std::printf("controller glyph tests: %d failures\n", g_failures); return 1; }
    std::printf("controller glyph tests passed\n");
    return 0;
}
