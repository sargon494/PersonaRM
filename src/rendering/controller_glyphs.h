#pragma once

// Controller glyphs (docs/CONTROLLER_GLYPHS.md): finds the games' own PS1 button icons as the GPU draws
// them, so the host can draw the player's controller glyph over each one. Display only: never changes
// VRAM or emulation. Pure logic, no SDL.
//
// An icon is a textured rectangle (sprite) whose texels (CLUT indices, so any palette matches)
// hash to a known value (kIcons in the .cpp). Each hit keeps the VRAM rect it was drawn to and a checksum
// of the pixels it left there; Visible() returns the hits inside the display area whose pixels are still
// those, so an icon vanishes with whatever erased it (a clear, a closed window, a fade).

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace personarm {

struct GpuDisplayArea;

/// The PS1 pad buttons the games draw as icons (the host names them "cross", "circle", ... "r1").
enum class PadIcon : uint8_t { Cross, Circle, Square, Triangle, L1, R1, Count };

class GlyphSpotter {
public:
    struct Hit {
        int32_t x = 0, y = 0, w = 0, h = 0;  // VRAM rect (drawing offset and widescreen squeeze applied)
        PadIcon icon = PadIcon::Cross;
        uint32_t sum = 0;                     // checksum of the 1x VRAM pixels in the rect after the draw
    };

    /// Research aid: write every distinct small sprite once as <hash>_<w>x<h>_tp<texpage>_uv<u>_<v>.png
    /// (decoded with the CLUT of its first draw) into `dir`, and log each draw to stdout. "" = off.
    void SetDumpDir(const std::string& dir) { m_dump_dir = dir; }

    /// A textured rectangle: texpage (E1h bits 0-8), CLUT attribute, texel rect (u, v, tw, th) and the VRAM
    /// rect it is drawn to. Called by Ps1Gpu before it rasterizes; Drawn() after the 1x pass.
    void OnSprite(const std::vector<uint16_t>& vram, uint32_t texpage, uint16_t clut, int32_t u, int32_t v, int32_t tw,
                  int32_t th, int32_t x, int32_t y, int32_t w, int32_t h);
    void Drawn(const std::vector<uint16_t>& vram);

    /// Hits inside the display area whose pixels are unchanged; drops the stale ones.
    std::vector<Hit> Visible(const std::vector<uint16_t>& vram, const GpuDisplayArea& d);

    /// Texel hash of a sprite (CLUT indices for 4/8-bit, colours for 15-bit): the kIcons key.
    static uint32_t TexelHash(const std::vector<uint16_t>& vram, uint32_t texpage, int32_t u, int32_t v, int32_t tw, int32_t th);
    /// The icon of a texel hash (the built-in table, then AddIcon), or PadIcon::Count.
    PadIcon Lookup(uint32_t hash) const;
    /// One more icon: a tw x th sprite, all of it (tests: synthetic textures).
    void AddIcon(uint32_t hash, PadIcon icon, int32_t tw, int32_t th) { m_extra.push_back({hash, icon, tw, th}); }

private:
    static uint32_t Sum(const std::vector<uint16_t>& vram, const Hit& h);
    std::vector<Hit> m_hits;
    struct Extra { uint32_t hash; PadIcon icon; int32_t tw, th; };
    std::vector<Extra> m_extra;
    bool m_pending = false;  // m_hits.back() waits for its checksum (Drawn)
    std::string m_dump_dir;
    std::vector<uint32_t> m_dumped;
};

} // namespace personarm
