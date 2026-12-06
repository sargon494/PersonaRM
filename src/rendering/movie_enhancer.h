#pragma once
// video.fmv_quality "enhanced" (docs/MOVIES.md): a second, display-only decode of the game's movies.
//
// The emulated MDEC keeps producing exactly what it always did; that is what reaches RAM and VRAM, save
// states and frame hashes. As a mdec::MacroblockTap this class also gets every 24bpp colour macroblock's
// dequantized coefficients and remembers a float decode of it (float IDCT, no rounding to 8 bits), keyed
// by a hash of the exact 768 bytes the MDEC output. At present time the 24bpp display is cut into 16x16
// tiles; a tile whose VRAM bytes hash to a remembered macroblock is shown from the float decode, any other
// tile (subtitles drawn over a movie, a still picture) from its exact VRAM pixels. On the whole picture
// it then applies a light deblocking filter on the 8x8 block edges, smooth (bilinear, MPEG-1 centred)
// 4:2:0 chroma upsampling instead of the MDEC's nearest, and a float YCbCr -> RGB conversion.

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "rendering/mdec_decoder.h"

namespace personarm {

class MovieEnhancer : public mdec::MacroblockTap {
public:

    void OnMacroblock(const int16_t coef[6][64], const uint8_t qscale[6], const uint8_t out[768]) override;

    /// The enhanced w x h picture (0xAABBGGRR) of the 24bpp display at VRAM (x halfwords, y). False (rgba
    /// untouched) when no tile matched a decoded macroblock: not a movie, show the exact picture.
    bool Render(const std::vector<uint16_t>& vram, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                std::vector<uint32_t>& rgba);

    /// Catmull-Rom upscale of a w x h 0xAABBGGRR picture by the whole factor f (1 = copy).
    static void Upscale(const std::vector<uint32_t>& src, int w, int h, int f, std::vector<uint32_t>& dst);

    /// Float 8x8 IDCT of dequantized coefficients (raster order), in the units of mdec::Idct with the
    /// standard scale table (signed pixel values, no rounding or clamping).
    static void FloatIdct(const int16_t coef[64], float out[64]);

    /// The light deblocking filter on one block edge: p[0..2] the pixels before it (p[0] next to the edge),
    /// q[0..2] after it, `step` their distance in the plane, q_scale of the blocks. Exposed for tests.
    static void DeblockEdge(float* p0, float* q0, int step, int q_scale);

    static uint64_t HashTile(const uint8_t* bytes, size_t n);

    size_t Cached() const { return m_index.size(); }
    uint64_t Tapped() const { return m_tapped; }
    uint32_t LastHits() const { return m_last_hits; }
    uint32_t LastTiles() const { return m_last_tiles; }

private:
    struct Macroblock {
        float y[256];        // 16x16 luma, signed (-128..127 range)
        float cb[64], cr[64];  // 8x8 chroma
        uint8_t q = 0;       // largest q_scale of the six blocks
    };
    const Macroblock* Find(uint64_t key) const;
    // Hits of the tile grid at phase (ox, oy) over the tiles [i0, i1) x [j0, j1) of the display.
    uint32_t CountHits(const std::vector<uint16_t>& vram, uint32_t x, uint32_t y, int ox, int oy, int i0, int i1,
                       int j0, int j1) const;

    static constexpr size_t kCapacity = 4096;  // about 13 pictures of 320x240: the decode runs a picture ahead
    std::vector<Macroblock> m_ring;
    std::vector<uint64_t> m_ring_key;
    size_t m_next = 0;
    std::unordered_map<uint64_t, uint32_t> m_index;  // exact-output hash -> m_ring slot
    uint64_t m_tapped = 0, m_tapped_at_search = 0;  // phase search: at most once per ~3 pictures of new macroblocks
    int m_ox = 0, m_oy = 0;  // tile grid phase, pixels from the display origin
    uint32_t m_last_hits = 0, m_last_tiles = 0;
    std::vector<float> m_y, m_cb, m_cr;  // Render scratch planes
    std::vector<uint8_t> m_q, m_hit;     // per tile
};

} // namespace personarm
