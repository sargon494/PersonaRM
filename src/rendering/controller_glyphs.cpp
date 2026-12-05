#include "rendering/controller_glyphs.h"

#include "core/hash.h"
#include "loader/png_codec.h"
#include "rendering/ps1_gpu.h"

#include <algorithm>
#include <filesystem>

namespace personarm {
namespace {
constexpr uint32_t kW = PS1_VRAM_WIDTH, kH = PS1_VRAM_HEIGHT;

// Texel hashes of the games' button icons; (x, y, w, h) = the icon inside the sprite, in texels (w 0 = all of it).
// docs/CONTROLLER_GLYPHS.md has where each one is and where the games draw it.
// tw x th = the sprite's texel size (only sprites of these sizes are hashed).
struct Icon { uint32_t hash; PadIcon icon; int32_t tw, th, x, y, w, h; };
constexpr Icon kIcons[] = {
    // System sheet, 4-bit, texpage 0x1F / 0x3F (VRAM 960,256), the same texels in EP JP, EP US and IS.
    {0x778A76EEu, PadIcon::Square, 16, 16, 0, 0, 0, 0},     // U 200 V 104
    {0xCFCD4AEEu, PadIcon::Triangle, 16, 16, 0, 0, 0, 0},   // U 200 V 120 (item menu: event items)
    {0xDD5924CEu, PadIcon::Cross, 16, 16, 0, 0, 0, 0},      // U 200 V 136
    {0xDE9D6BC6u, PadIcon::Circle, 16, 16, 0, 0, 0, 0},     // U 200 V 152
    {0x97895517u, PadIcon::L1, 24, 16, 0, 0, 18, 10},       // U 0 V 224 (battle Analyze: previous page)
    {0x5EDFA144u, PadIcon::R1, 24, 8, 0, 0, 19, 8},         // U 0 V 240 (battle Analyze: next page)
};

uint16_t Word(const std::vector<uint16_t>& vram, uint32_t x, uint32_t y) { return vram[(y & (kH - 1)) * kW + (x & (kW - 1))]; }

// Texel (u, v) of a texpage: CLUT index (4/8-bit) or colour (15-bit).
uint16_t Texel(const std::vector<uint16_t>& vram, uint32_t texpage, uint32_t u, uint32_t v) {
    const uint32_t px = (texpage & 0xF) * 64, py = (texpage >> 4 & 1) * 256 + (v & 0xFF), mode = texpage >> 7 & 3;
    u &= 0xFF;
    if (mode == 0) return Word(vram, px + u / 4, py) >> (u & 3) * 4 & 0xF;
    if (mode == 1) return Word(vram, px + u / 2, py) >> (u & 1) * 8 & 0xFF;
    return Word(vram, px + u, py);
}

const Icon* Find(uint32_t hash) {
    for (const Icon& i : kIcons)
        if (i.hash == hash) return &i;
    return nullptr;
}
} // namespace

uint32_t GlyphSpotter::TexelHash(const std::vector<uint16_t>& vram, uint32_t texpage, int32_t u, int32_t v, int32_t tw, int32_t th) {
    std::vector<uint8_t> b;
    b.reserve(size_t(tw) * th * 2 + 3);
    b.push_back(uint8_t(texpage >> 7 & 3)), b.push_back(uint8_t(tw)), b.push_back(uint8_t(th));
    for (int32_t y = 0; y < th; ++y)
        for (int32_t x = 0; x < tw; ++x) {
            const uint16_t t = Texel(vram, texpage, uint32_t(u + x), uint32_t(v + y));
            b.push_back(uint8_t(t)), b.push_back(uint8_t(t >> 8));
        }
    return Fnv1a32(b.data(), b.size());
}

PadIcon GlyphSpotter::Lookup(uint32_t hash) const {
    if (const Icon* i = Find(hash)) return i->icon;
    for (const Extra& e : m_extra)
        if (e.hash == hash) return e.icon;
    return PadIcon::Count;
}

uint32_t GlyphSpotter::Sum(const std::vector<uint16_t>& vram, const Hit& h) {
    uint32_t s = 0x811C9DC5u;
    for (int32_t y = 0; y < h.h; ++y)
        for (int32_t x = 0; x < h.w; ++x) s = (s ^ Word(vram, uint32_t(h.x + x), uint32_t(h.y + y))) * 0x01000193u;
    return s;
}

void GlyphSpotter::OnSprite(const std::vector<uint16_t>& vram, uint32_t texpage, uint16_t clut, int32_t u, int32_t v,
                            int32_t tw, int32_t th, int32_t x, int32_t y, int32_t w, int32_t h) {
    m_pending = false;
    if (w <= 0 || h <= 0) return;
    if (m_dump_dir.empty()) {  // hash only sprites of an icon's size (not the 12x12 font, not 3D)
        bool size = false;
        for (const Icon& i : kIcons) size |= i.tw == tw && i.th == th;
        for (const Extra& e : m_extra) size |= e.tw == tw && e.th == th;
        if (!size) return;
    } else if (tw < 6 || th < 6 || tw > 48 || th > 48) return;
    const uint32_t hash = TexelHash(vram, texpage, u, v, tw, th);
    if (!m_dump_dir.empty()) {  // research aid
        std::printf("[glyphs] sprite %08X %dx%d tp=%03X clut=%04X uv=%d,%d at %d,%d %dx%d\n", hash, tw, th, texpage & 0x1FF,
                    clut, u, v, x, y, w, h);
        if (std::find(m_dumped.begin(), m_dumped.end(), hash) == m_dumped.end()) {
            m_dumped.push_back(hash);
            const uint32_t mode = texpage >> 7 & 3, cx = (clut & 0x3F) * 16, cy = clut >> 6 & 0x1FF;
            std::vector<uint8_t> rgba(size_t(tw) * th * 4);
            for (int32_t ty = 0; ty < th; ++ty)
                for (int32_t tx = 0; tx < tw; ++tx) {
                    uint16_t t = Texel(vram, texpage, uint32_t(u + tx), uint32_t(v + ty));
                    if (mode < 2) t = Word(vram, cx + t, cy);
                    uint8_t* o = &rgba[(size_t(ty) * tw + tx) * 4];
                    o[0] = uint8_t((t & 31) << 3), o[1] = uint8_t((t >> 5 & 31) << 3), o[2] = uint8_t((t >> 10 & 31) << 3), o[3] = t ? 255 : 0;
                }
            std::error_code ec;
            std::filesystem::create_directories(m_dump_dir, ec);
            char name[96];
            std::snprintf(name, sizeof name, "/%08X_%dx%d_tp%03X_uv%d_%d.png", hash, tw, th, texpage & 0x1FF, u, v);
            PngCodec::EncodeToFile(m_dump_dir + name, uint32_t(tw), uint32_t(th), rgba.data());
        }
    }
    const PadIcon icon = Lookup(hash);
    if (icon == PadIcon::Count) return;
    if (const Icon* i = Find(hash); i && i->w) {  // the icon's part of the sprite, scaled like the sprite (widescreen squeezes it)
        x += i->x * w / tw, y += i->y * h / th;
        w = std::max(1, i->w * w / tw), h = std::max(1, i->h * h / th);
    }
    // The same place drawn again replaces its hit.
    m_hits.erase(std::remove_if(m_hits.begin(), m_hits.end(), [&](const Hit& o) { return o.x == x && o.y == y && o.w == w && o.h == h; }),
                 m_hits.end());
    if (m_hits.size() >= 256) m_hits.erase(m_hits.begin());  // shortcut: a bounded list, the oldest go first
    m_hits.push_back({x, y, w, h, icon, 0});
    m_pending = true;
}

void GlyphSpotter::Drawn(const std::vector<uint16_t>& vram) {
    if (m_pending) m_hits.back().sum = Sum(vram, m_hits.back());
    m_pending = false;
}

std::vector<GlyphSpotter::Hit> GlyphSpotter::Visible(const std::vector<uint16_t>& vram, const GpuDisplayArea& d) {
    m_hits.erase(std::remove_if(m_hits.begin(), m_hits.end(), [&](const Hit& h) { return Sum(vram, h) != h.sum; }), m_hits.end());
    std::vector<Hit> out;
    const int32_t dw = d.width ? d.width : 320, dh = d.height ? d.height : 240;
    for (const Hit& h : m_hits)
        if (h.x >= d.x && h.y >= d.y && h.x + h.w <= d.x + dw && h.y + h.h <= d.y + dh) out.push_back(h);
    return out;
}

} // namespace personarm
