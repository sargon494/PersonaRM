#pragma once
// video.widescreen_edges "glow" (docs/WIDESCREEN.md, "Room edges"): a dim, blurred continuation of the set into the
// void beside it, for the sides of a widescreen picture. Display only: reads VRAM, never writes it.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "rendering/ps1_gpu.h"

namespace personarm {

/// The glow layer of the w x h 1x picture at (dx, dy) in VRAM, to be blended over it with MAX (0 = nothing there).
/// drawn = Ps1Gpu::GetDrawn of that VRAM; num/den = the GTE widescreen factor (the 4:3 view covers that part of w).
/// Only void pixels get any, none in the middle of the 4:3 view. The HUD is ignored, so a portrait does not light the
/// void. No state: it changes exactly as smoothly as the picture. False: nothing to add.
inline bool EdgeGlow(const std::vector<uint16_t>& vram, const std::vector<uint8_t>& drawn, uint32_t dx, uint32_t dy,
                     int w, int h, int num, int den, std::vector<uint32_t>& out) {
    constexpr int kCell = 16, kRadius = 5;  // px per cell (every 2nd pixel each way sampled); blur radius in cells
    constexpr float kSigma = 2.f, kDim = 0.35f;
    if (drawn.size() != PS1_VRAM_WORDS || w < kCell || h < kCell) return false;
    const auto at = [&](int x, int y) { return ((dy + uint32_t(y)) & 511) * PS1_VRAM_WIDTH + ((dx + uint32_t(x)) & 1023); };
    // Weight by column: 0 up to 32 px inside the old 4:3 edge, 1 from 16 px outside it.
    std::vector<float> side(w);
    const float start = float(w) * float(num) / float(2 * den) - 32.f;
    for (int x = 0; x < w; ++x) {
        const float t = std::clamp((std::fabs(float(x) + 0.5f - float(w) / 2) - start) / 48.f, 0.f, 1.f);
        side[x] = t * t * (3 - 2 * t);
    }

    // Per cell: scene colour sum (5-bit), scene pixels with a known colour (no HUD over them), scene pixels.
    using Cell = std::array<float, 5>;
    const int cw = (w + kCell - 1) / kCell, ch = (h + kCell - 1) / kCell;
    std::vector<Cell> a(size_t(cw) * ch, Cell{}), b(a.size());
    bool any = false;
    for (int y = 0; y < h; y += 2)
        for (int cx = 0; cx < cw; ++cx) {
            uint32_t n[5] = {};
            for (int x = cx * kCell; x < std::min(w, (cx + 1) * kCell); x += 2) {
                const size_t i = at(x, y);
                const uint8_t d = drawn[i];
                any |= !d && side[x] > 0;
                const uint32_t known = d == Ps1Gpu::kDrawnScene, p = known ? vram[i] : 0;
                n[0] += p & 31, n[1] += p >> 5 & 31, n[2] += p >> 10 & 31, n[3] += known, n[4] += d & Ps1Gpu::kDrawnScene;
            }
            Cell& c = a[size_t(y / kCell) * cw + cx];
            for (int k = 0; k < 5; ++k) c[k] += float(n[k]);
        }
    if (!any) return false;

    float kernel[kRadius + 1], sum = 0;
    for (int i = 0; i <= kRadius; ++i) kernel[i] = std::exp(-float(i * i) / (2 * kSigma * kSigma)), sum += kernel[i] * (i ? 2 : 1);
    for (float& k : kernel) k /= sum * kCell / 2;  // two passes: the mean per sample
    const auto blur = [&](const std::vector<Cell>& from, std::vector<Cell>& to, bool horizontal) {
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x) {
                Cell r{};
                for (int i = -kRadius; i <= kRadius; ++i) {
                    const Cell& s = horizontal ? from[size_t(y) * cw + std::clamp(x + i, 0, cw - 1)]
                                               : from[size_t(std::clamp(y + i, 0, ch - 1)) * cw + x];
                    const float kw = kernel[std::abs(i)];
                    for (int k = 0; k < 5; ++k) r[k] += s[k] * kw;
                }
                to[size_t(y) * cw + x] = r;
            }
    };
    blur(a, b, true);
    blur(b, a, false);
    for (Cell& c : a) {
        // The mean scene colour around (8-bit), dimmed. It fades out with the share of scene around (1/2 at a straight
        // edge), and where there is hardly any void: the 1-px cracks between a set's polygons are not its edge.
        const float fade = std::min(1.f, 2 * c[4]) * std::clamp(4 * (1 - c[4]) - 0.25f, 0.f, 1.f);
        const float k = c[3] > 0 ? 8 * kDim * fade / c[3] : 0.f;
        c[0] *= k, c[1] *= k, c[2] *= k;
    }
    out.assign(size_t(w) * h, 0);
    for (int y = 0; y < h; ++y) {
        const float fy = std::clamp((float(y) + 0.5f) / kCell - 0.5f, 0.f, float(ch - 1));
        const int y0 = int(fy), y1 = std::min(y0 + 1, ch - 1);
        for (int x = 0; x < w; ++x) {
            if (side[x] <= 0 || drawn[at(x, y)]) continue;
            const float fx = std::clamp((float(x) + 0.5f) / kCell - 0.5f, 0.f, float(cw - 1));
            const int x0 = int(fx), x1 = std::min(x0 + 1, cw - 1);
            uint32_t p = 0xFF000000u;
            for (int k = 0; k < 3; ++k) {
                const auto g = [&](int cx, int cy) { return a[size_t(cy) * cw + cx][k]; };
                const float top = g(x0, y0) + (g(x1, y0) - g(x0, y0)) * (fx - x0), bot = g(x0, y1) + (g(x1, y1) - g(x0, y1)) * (fx - x0);
                p |= uint32_t((top + (bot - top) * (fy - y0)) * side[x] + 0.5f) << (8 * k);
            }
            out[size_t(y) * w + x] = p;
        }
    }
    return true;
}

} // namespace personarm
