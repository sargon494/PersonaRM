#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <unordered_map>

namespace personarm {

/// PGXP for the battle backdrops (docs/PGXP.md): a wall of textured tiles the game bends on the CPU, in whole pixels, so
/// each corner hops a PS1 pixel at its own moment and the wall shakes at high resolution. Every corner is followed from
/// one game frame to the next (position and speed) and drawn at a smoothed point at most 3/4 px from its pixel's
/// centre. Corners are kept by their vertex word: tiles sharing one get the same point, so no seam can open.
class BackdropSmoother {
public:
    /// The textured quad xy (texture tex = texpage | CLUT << 16), not 3D, drawn in emulated frame `frame`. False: not a
    /// backdrop tile, or 3D was already drawn this frame (Note3D): draw it as it is.
    bool Tile(const uint32_t* xy, uint32_t tex, uint64_t frame, float* x, float* y) {
        if (m_3d == frame) return false;
        // a texture is a backdrop's while some of its tiles are bent (no sprite, glyph or window is)
        if (Y(xy[0]) != Y(xy[1]) && X(xy[0]) != X(xy[2]) && X(xy[1]) != X(xy[3])) m_bent = tex, m_bent_at = frame, m_any = true;
        if (!m_any || tex != m_bent || frame - m_bent_at > 2) return false;
        if (frame != m_frame) {
            m_prev.swap(m_cur), m_cur.clear();
            if (frame - m_frame > 8) m_prev.clear();
            m_frame = frame;
        }
        for (int i = 0; i < 4; ++i) {
            const Corner& c = At(xy[i]);
            x[i] = c.x, y[i] = c.y;
        }
        return true;
    }
    void Note3D(uint64_t frame) { m_3d = frame; }

private:
    struct Corner { float x = 0, y = 0, vx = 0, vy = 0; };
    static int32_t X(uint32_t w) { return int32_t(w << 21) >> 21; }
    static int32_t Y(uint32_t w) { return int32_t((w >> 16) << 21) >> 21; }
    static uint32_t Key(int32_t x, int32_t y) { return (uint32_t(x) & 0x7FF) | (uint32_t(y) & 0x7FF) << 11; }
    const Corner& At(uint32_t w) {
        const int32_t ix = X(w), iy = Y(w);
        const auto [it, fresh] = m_cur.try_emplace(Key(ix, iy));
        Corner& c = it->second;
        if (!fresh) return c;
        const float cx = float(ix) + 0.5f, cy = float(iy) + 0.5f;
        c.x = cx, c.y = cy;
        const Corner* from = nullptr;  // the nearest corner of the last frame, up to 2 px away (tiles are 16 px or more)
        for (int r = 0, best = 99; r < 25; ++r) {
            const int dx = r % 5 - 2, dy = r / 5 - 2, d = std::abs(dx) + std::abs(dy);
            if (d >= best) continue;
            if (const auto p = m_prev.find(Key(ix + dx, iy + dy)); p != m_prev.end()) best = d, from = &p->second;
        }
        if (!from) return c;
        constexpr float kPos = 0.3f, kSpeed = 0.05f, kFar = 0.75f;
        const float px = from->x + from->vx, py = from->y + from->vy;
        c.x = std::clamp(px + kPos * (cx - px), cx - kFar, cx + kFar), c.vx = from->vx + kSpeed * (cx - px);
        c.y = std::clamp(py + kPos * (cy - py), cy - kFar, cy + kFar), c.vy = from->vy + kSpeed * (cy - py);
        return c;
    }

    std::unordered_map<uint32_t, Corner> m_cur, m_prev;
    uint64_t m_frame = 0, m_3d = UINT64_MAX, m_bent_at = 0;
    uint32_t m_bent = 0;
    bool m_any = false;
};

} // namespace personarm
