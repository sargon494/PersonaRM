#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/logger.h"

namespace personarm {

/// Widescreen 2D/3D split (emulator-side, not hardware; docs/WIDESCREEN.md). With the GTE widescreen hack
/// the 320-px frame is shown at W:H, so 2D drawn on a 3D scene (dialogue boxes, text, portraits) would be
/// stretched. The GTE notes every screen XY that RTPS/RTPT produce; the GPU asks whether a primitive's
/// vertices are among them (as PGXP / DuckStation match GTE output to GP0 vertices). A primitive with no
/// GTE vertex is 2D, and the order of the GP0 stream tells what kind:
///  - background: 2D before the frame's first 3D primitive (the battle panorama wall) stays full width; a
///    drawing environment returning to the area of this frame's 3D does not start a new frame, and there a
///    texture drawn as background in the last frames stays background;
///  - screen-anchored overlay: 2D (not a scene sprite) touching the left or right edge of the drawing area
///    or covering nearly all of it (fades, the corridor's darkening vignette, letterbox bars), and the
///    untextured 2D drawn right after it: left as drawn, so it spans the whole wide picture;
///  - scene sprite: textured 2D after a 3D primitive (field and battle characters: flat quads placed at a
///    projected point). The pieces of one character (one run, each near the ones before; another palette over another shadow starts the next) are squeezed by
///    num/den around one anchor: the centre of the character's shadow (a GTE triangle fan drawn before it)
///    when one is near, else the first piece's centre. The character keeps its shape and its place;
///  - HUD: any other 2D (after a non-drawing GP0 command, a line or an untextured primitive) is squeezed
///    toward the screen centre, so the 4:3 layout sits in the middle of the wide picture.
/// Textured 2D keeps its scene/HUD decision per texture (texpage + CLUT) unless the stream disagrees for
/// kStickyFrames frames, so a portrait or a font cannot flip between frames. Safety net: a large
/// semi-transparent 2D layer that is neither centred nor screen-anchored cannot be placed; the scene then
/// falls back to 4:3 (GTE not widened, nothing squeezed, host pillarbox) until none has been seen for
/// kFallbackFrames frames. num/den = the GTE's 4H/3W, so squeezed 2D keeps 4:3 proportions.
class Widescreen2D {
public:
    Widescreen2D(int32_t num, int32_t den) : m_num(num), m_den(den > 0 ? den : 1), m_seen(1u << 22, 0) {}

    /// A GTE screen XY word (SXY2 after RTPS/RTPT: X in bits 0-15, Y in bits 16-31).
    void NoteProjected(uint32_t sxy) {
        m_seen[Key(sxy)] = m_gen;
        m_last_projection = m_gen;
        m_any = true;
    }

    /// PGXP-style precision (docs/PGXP.md; display only): also keep each projected vertex's screen position
    /// before SXY rounds it to whole pixels, and its depth, for the GPU renderer to draw with. Off by default.
    void EnablePrecise(bool on) { m_prec.assign(on ? kPrecSlots : 0, PrecEntry{}); }
    bool PreciseOn() const { return !m_prec.empty(); }
    /// RTPS/RTPT: the SXY word, MAC0 of X and Y (16.16, before SXY's shift and saturation), SZ3 and the
    /// command's number (the vertices of one RTPT share it; default: a number of its own).
    void NotePrecise(uint32_t sxy, int64_t mx, int64_t my, uint32_t sz, uint32_t group = 0) {
        const uint32_t k = Key(sxy);
        PrecEntry& e = m_prec[Find(k)];
        // float rounds x.99999 up to the next whole pixel, outside the word's pixel: keep it inside
        const auto fl = [](int64_t m) { const float f = float(double(m) / 65536.0); return f >= float((m >> 16) + 1) ? std::nextafter(f, -1e9f) : f; };
        const float x = fl(mx), y = fl(my), w = sz ? float(sz) : -1.f;
        if (!group) group = ++m_prec_auto | 0x80000000u;
        if (e.gen != m_gen || e.key != k) e.key = k, e.gen = m_gen, e.n = 0;
        // The same vertex again (re-projected for another polygon, or one corner of two meshes): it adds the
        // command to its recent ones and takes the newest value. Another vertex rounding to this pixel is a
        // candidate of its own (a dense model has several at nearly the same depth: newest-wins gave its
        // polygons another vertex's point, a jump of up to a pixel whenever the drawing order changed).
        int i = 0;
        while (i < e.n && !(std::fabs(e.c[i].x - x) < 1.f / 64 && std::fabs(e.c[i].y - y) < 1.f / 64 && (w < 0) == (e.c[i].w < 0) &&
                            std::fabs(e.c[i].w - w) <= e.c[i].w / 32))
            ++i;
        PrecCand c{x, y, w, {group}, 1};
        if (i < e.n) {
            c.g = e.c[i].g, c.ng = e.c[i].ng;
            if (c.g[(c.ng - 1) % kPrecGroups] != group) c.g[c.ng++ % kPrecGroups] = group;
        }
        if (i == e.n && e.n == kPrecCands) i = 0;  // full: the oldest goes
        else if (i == e.n) ++e.n;
        for (; i + 1 < e.n; ++i) e.c[i] = e.c[i + 1];  // newest last
        e.c[e.n - 1] = c;
    }
    /// The precise position (vertex-word space: GP0 X / Y, drawing offset not applied) and depth of a GP0
    /// vertex word the GTE produced in the last kKeepFrames frames (the newest, when several vertices of a
    /// frame share the pixel). False when unknown, SZ3 is 0, or the precise point is not inside the word's
    /// pixel (SXY saturated, or another vertex rounded there).
    bool Precise(uint32_t xy, float& x, float& y, float& w) const {
        const PrecEntry* e = Live(xy);
        if (!e || !Usable(xy, e->c[e->n - 1])) return false;
        x = e->c[e->n - 1].x, y = e->c[e->n - 1].y, w = e->c[e->n - 1].w;
        return true;
    }
    /// Every vertex of a polygon (n words), or false. A vertex with several candidates (vertices of the frame
    /// in its pixel) takes the one projected by the same GTE commands as the polygon's unambiguous vertices
    /// (an RTPT projects a triangle's three corners; the nearest commands otherwise), then the one whose depth
    /// is nearest theirs (another would bend the texture); with no unambiguous vertex, the newest with depth 0
    /// (unknown: affine).
    bool PrecisePolygon(const uint32_t* xy, int n, float* x, float* y, float* w) const {
        const PrecEntry* e[4];
        bool alt[4] = {};
        float ref = 0;
        int nref = 0;
        for (int i = 0; i < n; ++i) {
            if (!Precise(xy[i], x[i], y[i], w[i])) return false;
            e[i] = Live(xy[i]);
            for (int j = 0; j + 1 < e[i]->n; ++j) alt[i] |= Usable(xy[i], e[i]->c[j]);
            if (!alt[i]) ref += w[i], ++nref;
        }
        for (int i = 0; i < n; ++i) {
            if (!alt[i]) continue;
            if (!nref) { w[i] = 0; continue; }
            uint64_t best_d = UINT64_MAX;
            float best_z = 0;
            for (int j = 0; j < e[i]->n; ++j) {
                const PrecCand& c = e[i]->c[j];
                if (!Usable(xy[i], c)) continue;
                uint64_t d = 0;
                for (int r = 0; r < n; ++r)
                    if (!alt[r]) d += Apart(c, e[r]->c[e[r]->n - 1]);
                const float z = std::fabs(c.w - ref / float(nref));
                if (d < best_d || (d == best_d && z < best_z)) best_d = d, best_z = z, x[i] = c.x, y[i] = c.y, w[i] = c.w;
            }
        }
        return true;
    }
    /// Debug (PRM_PGXP_WHY): why Precise(xy) fails. 0 ok, 1 never projected (CPU-made word), 2 projected but
    /// its entry was evicted, 3 entry too old, 4 SZ3 0, 5 saturated, 6 precise point outside the word's pixel
    /// (dx, dy: precise - word).
    int PreciseWhy(uint32_t xy, float& dx, float& dy) const {
        float x, y, w;
        dx = dy = 0;
        if (Precise(xy, x, y, w)) return 0;
        const PrecEntry* e = Live(xy);
        if (!e) {
            if (Projected(xy)) return 2;
            if (!m_prec.empty()) {
                const PrecEntry& o = m_prec[Find(Key(xy))];
                if (o.gen != 0 && o.key == Key(xy)) return 3;
            }
            return 1;
        }
        const PrecCand& c = e->c[e->n - 1];
        if (c.w < 0) return 4;
        dx = c.x - float(int32_t((xy & 0x7FF) << 21) >> 21), dy = c.y - float(int32_t(((xy >> 16) & 0x7FF) << 21) >> 21);
        return std::fabs(c.x) >= 1023.f || std::fabs(c.y) >= 1023.f ? 5 : 6;
    }
    uint64_t FrameCount() const { return m_frames; }
    /// Once per emulated frame (VBlank).
    void NextFrame() {
        ++m_frames;
        m_stall = m_drew ? 0 : uint16_t(std::min<int>(m_stall + 1, kMaxStall + 1));
        m_drew = false;
        if (++m_gen == 0) {  // generation counter wrapped (~18 min): forget everything
            std::fill(m_seen.begin(), m_seen.end(), uint16_t(0));
            m_gen = 1, m_gen_3d = 0, m_any = false, m_fallback = false, m_fans.clear(), m_sticky.clear(), m_bg.clear(), m_hud.clear();
            std::fill(m_prec.begin(), m_prec.end(), PrecEntry{});
        }
    }
    /// GP0 vertex word (signed 11-bit X / Y, drawing offset not applied) produced by the GTE in the last
    /// Keep() frames. The game draws its ordering table a frame or two after projecting.
    bool Projected(uint32_t xy) const {
        const uint16_t e = m_seen[Key(xy)];
        return e != 0 && uint16_t(m_gen - e) <= Keep();
    }
    /// The primitive is 3D: 2 or more of its vertices came from the GTE (one match can be chance: a glyph on a stale
    /// projected point; a repeated corner counts once, or the dungeons' light circle broke up for a frame), or it is a quarter of a GTE quad the game split on the CPU (the cubes of IS battles 26-29): a
    /// corner from the GTE, whose two neighbours are halfway to two other projected corners.
    /// A textured quad with just 2 is 3D when a third corner is halfway from one of them to another projected point (half of a
    /// GTE quad): a sprite or a backdrop tile over dense scenery meets 2 of its points now and then, and for that
    /// picture it was filtered (Maya's legs blurred on the EP gears) or took the rest of the backdrop for sprites.
    /// Not the untextured ones: the black frame of the IS arenas has 2 GTE corners and 2 on the screen's edge.
    bool Is3D(const uint32_t* xy, int n, bool textured) const {
        int hits = 0, at = 0;
        bool hit[4] = {};
        for (int i = 0; i < n; ++i)
            if (Projected(xy[i]) && std::find(xy, xy + i, xy[i]) == xy + i) ++hits, at = i, hit[i & 3] = true;
        if (n != 4 || hits == 0 || hits > 2 || (hits == 2 && !textured)) return hits >= 2;
        if (hits == 1) return Halfway(xy[at], xy[at ^ 1]) && Halfway(xy[at], xy[at ^ 2]);
        for (int i = 0; i < 4; ++i)
            for (int k : {i ^ 1, i ^ 2})
                if (hit[i] && !hit[k] && Halfway(xy[i], xy[k])) return true;
        return false;
    }
    /// A 3D scene is up (the GTE projected in the last 30 frames). 2D-only screens (title, menus without a
    /// scene) are not classified.
    bool Scene() const { return m_any && uint16_t(m_gen - m_last_projection) < 30; }
    /// Safety net active: the GTE does not widen and the host presents 4:3.
    bool Fallback() const { return m_fallback && uint16_t(m_gen - m_fallback_gen) < kFallbackFrames; }
    /// The host presents W:H and 2D is squeezed.
    bool Wide() const { return Scene() && !Fallback(); }

    /// X of n vertices squeezed by num/den around cx, rounded down (truncating toward cx drew a piece
    /// across cx a pixel narrower). keep_width (textured HUD: text, icons): the leftmost vertex is squeezed
    /// and the others keep their offsets from it scaled and rounded, so a glyph is drawn the same width,
    /// with the same texel columns, wherever it is; squeezing each edge made a 17-px glyph 12 or 13 px by
    /// its place, so text changed shape as it moved. The live squeeze and the command-log replay share it.
    static void SqueezeX(int32_t* x, int n, int32_t cx, int32_t num, int32_t den, bool keep_width) {
        const auto sq = [&](int32_t v) {
            const int32_t a = (v - cx) * num;
            return cx + (a >= 0 ? a / den : -((den - 1 - a) / den));
        };
        if (!keep_width) {
            for (int i = 0; i < n; ++i) x[i] = sq(x[i]);
            return;
        }
        const int32_t lo = *std::min_element(x, x + n), slo = sq(lo);
        for (int i = 0; i < n; ++i) x[i] = slo + (2 * (x[i] - lo) * num + den) / (2 * den);
    }
    int32_t Num() const { return m_num; }
    int32_t Den() const { return m_den; }
    /// PGXP: the last Squeeze2D placed a scene sprite on a shadow whose centre the GTE projected; dx, dy = that
    /// centre's sub-pixel position minus its SXY word (0..1). The game places the sprite from the whole-pixel SXY.
    bool AnchorSub(float& dx, float& dy) const {
        dx = m_anchor_dx, dy = m_anchor_dy;
        return m_sub;
    }
    /// The last Squeeze2D kept the primitive's width (SqueezeX keep_width).
    bool KeptWidth() const { return m_kept; }

    /// Any GP0 command that is not a polygon, line or rectangle: what follows is HUD 2D. A drawing area
    /// (draw_env: E3h / E4h, PutDrawEnv) starts a new frame: 2D before its first 3D is background, unless the
    /// drawing area went elsewhere and came back, in the frame the 3D was drawn (same VBlank), to the area that
    /// 3D was drawn in (IS battles draw into a texture between the 3D and the HUD).
    /// An area inside the 3D's one in that frame is a clipped window (battle prompts): HUD, placed on the whole screen.
    /// area = drawing area top-left once the command applies.
    void OtherCommand(bool draw_env, uint32_t area = 0) {
        m_scene = m_group = m_overlay = false;
        if (!draw_env) return;
        m_area = area;
        if (area != m_area_3d) m_away = true, m_back = false;
        else if (m_away) m_away = false, m_back = true;
        const uint32_t ax = area & 0x3FF, ay = area >> 10, x3 = m_area_3d & 0x3FF, y3 = m_area_3d >> 10;
        m_window = area != m_area_3d && m_gen == m_gen_3d && ax >= x3 && int32_t(ax) < m_x2_3d && ay >= y3 && ay < y3 + 240;
        m_frame_3d = (m_back || m_window) && m_gen == m_gen_3d;
    }

    /// Squeeze a primitive's X coordinates (VRAM space, drawing offset applied; y likewise) if it is
    /// scene-sprite or HUD 2D; [x1, x2] is the drawing area. xy = the GP0 vertex words (3D needs 2 or more
    /// of them projected), null for rectangles, which are always 2D. tex = texpage | CLUT << 16 of a
    /// textured primitive. Returns the centre it squeezed around, or kNone (3D, background, overlay,
    /// fallback).
    int32_t Squeeze2D(const uint32_t* xy, int32_t* x, const int32_t* y, int n, int32_t x1, int32_t x2,
                      bool textured, bool semi, uint32_t tex) {
        m_drew = true;
        m_sub = false;
        int32_t lo = x[0], hi = x[0], ylo = y[0], yhi = y[0];
        for (int i = 0; i < n; ++i)
            lo = std::min(lo, x[i]), hi = std::max(hi, x[i]), ylo = std::min(ylo, y[i]), yhi = std::max(yhi, y[i]);
        if (xy && Is3D(xy, n, textured)) {
            // Into a texture (x 640 on, right of both frame buffers) a match is chance: an IS summon's sprite there took
            // over the 3D's area, and the characters jumped for a frame.
            if ((m_area & 0x3FF) >= 640) return kNone;
            m_frame_3d = m_scene = true, m_group = m_overlay = false;
            m_area_3d = m_area, m_gen_3d = m_gen, m_x1_3d = x1, m_x2_3d = x2, m_away = m_back = m_window = false;
            NoteFan(xy, x[0], y[0], n);
            return kNone;
        }
        m_prev_tri = kNoWord;
        if (!m_frame_3d) {
            if (textured) m_bg[tex] = m_gen;
            return kNone;
        }
        if (m_window) x1 = m_x1_3d, x2 = m_x2_3d;
        // Back in the 3D's area after drawing into a texture (IS battle summons): a texture drawn as background
        // in the last frames over a shadow, and not used as HUD in an ordinary frame, stays background (IS battle characters come
        // before the floor), not HUD.
        // Arenas that draw the characters after the floor have them as scene sprites: they stay that (as HUD they
        // jumped toward the centre 8 frames into every summon). So do characters over their shadow after a GP0 command
        // (EP battle effects).
        const auto st = textured ? m_sticky.find(tex) : m_sticky.end();
        const bool was_scene = st != m_sticky.end() && st->second.scene && uint16_t(m_gen - st->second.seen) <= kForget &&
                               (m_back || (!m_scene && FindFan(lo, hi, ylo, kNone) != kNone));
        if (m_back && textured && !was_scene) {
            auto it = m_bg.find(tex);
            // a texture used as HUD in an ordinary frame (the status panel, before a summon of any length) is not a character
            const bool hud = m_hud.count(tex) != 0;
            if (it != m_bg.end() && uint16_t(m_gen - it->second) <= Keep() && !hud &&
                FindFan(lo, hi, ylo, kNone) != kNone) {
                it->second = m_gen;
                return kNone;
            }
        }
        if (!textured) m_scene = false;
        const bool scene = textured && Sticky(tex, m_scene || was_scene);
        const int32_t w = x2 - x1 + 1;
        int32_t cx = (x1 + x2 + 1) / 2;
        if (scene) {
            m_overlay = false;
            // A piece touching the group with another palette pair (two 16-colour CLUTs side by side, hence
            // >> 17) over another shadow is the next character (a party bunched up while running); without
            // its own shadow it is part of this one (a corpse's blood pool).
            int32_t fan = kNone;
            const bool apart = lo > m_group_hi + kNear || hi < m_group_lo - kNear;
            if (m_group && !apart && tex >> 17 != m_group_clut) fan = FindFan(lo, hi, ylo, kNone);
            if (!m_group || apart || (fan != kNone && fan != m_anchor)) {
                m_group = true, m_group_lo = lo, m_group_hi = hi, m_group_clut = tex >> 17;
                m_anchor = fan != kNone ? fan : FindFan(lo, hi, ylo, (lo + hi + 1) / 2);
                m_anchor_sub = false;
                for (auto f = m_fans.rbegin(); f != m_fans.rend() && uint16_t(m_gen - f->gen) <= Keep(); ++f)
                    if (f->x == m_anchor) {
                        m_anchor_sub = f->sub, m_anchor_dx = f->dx, m_anchor_dy = f->dy;
                        break;
                    }
            }
            m_sub = m_anchor_sub;
            m_group_lo = std::min(m_group_lo, lo), m_group_hi = std::max(m_group_hi, hi);
            m_piece = {lo, hi, ylo, yhi}, m_piece_tex = tex;
            cx = m_anchor;
        } else {
            // An opaque untextured polygon inside the scene sprite just drawn (IS dungeon compass: the player
            // marker in its ring, drawn right after the floor) makes that texture HUD, as the rest of the
            // compass already is; a character has no untextured pieces.
            if (m_group && !textured && !semi && xy && n >= 3 && lo >= m_piece[0] && hi <= m_piece[1] &&
                ylo >= m_piece[2] && yhi <= m_piece[3])
                m_sticky[m_piece_tex] = {false, m_gen, 0, 0};
            m_group = false;
            // A line starts an overlay only when it spans the whole width: the soft edge of a wipe (1-px
            // gouraud lines, Kismet floor transition) crosses the screen edge but belongs with the wipe.
            const bool line = xy && n == 2;
            // A texture already drawn as HUD stays HUD at the edge: a rotating compass letter reaching the
            // edge (IS / EP dungeon compass W) was stretched there, up to 40 px away from its ring. So does a piece
            // as small as the battle menus' hand cursor (x 2), which was drawn 40 px to the left of its menu, and the
            // summon aura (back in the 3D area).
            const bool hud_tex = textured && (m_back || hi - lo <= 16 || m_hud.count(tex) != 0);
            const bool anchored = line ? lo <= x1 && hi >= x2
                                       : ((lo <= x1 + kEdge || hi >= x2 - kEdge) && !hud_tex) || (hi - lo) * 16 >= w * 15;
            // Untextured 2D right after an overlay piece is part of it (the vignette's inner ring, the
            // wipe's edge lines between its black rows).
            if (anchored || (m_overlay && !textured)) {
                m_overlay = true;
                return kNone;
            }
            m_overlay = false;
            if (semi && !m_window && (hi - lo) * 4 >= w * 3 && std::abs(lo + hi - x1 - x2) * 8 > w) Uncertain(lo, hi, ylo);
        }
        if (textured && !scene && !m_back) m_hud.insert(tex);
        if (Fallback()) return kNone;
        m_kept = textured && !scene;
        SqueezeX(x, n, cx, m_num, m_den, m_kept);
        return cx;
    }

    static constexpr int32_t kNone = INT32_MIN;
    static constexpr uint16_t kKeepFrames = 2;
    static constexpr int32_t kEdge = 4;           // px from the drawing area edge that still counts as touching it
    static constexpr int32_t kNear = 16;          // px between two pieces of one character (arm, head, legs)
    static constexpr uint16_t kStickyFrames = 8;  // frames a texture's scene/HUD context must disagree to flip
    static constexpr uint16_t kForget = 60;       // frames unused after which a texture's decision starts over
    static constexpr uint16_t kFallbackFrames = 120;
    static constexpr uint16_t kMaxStall = 6;      // VBlanks without drawing that still count as a slow frame

private:
    struct Fan { int32_t x, y; uint16_t gen; bool sub; float dx, dy; };  // sub: the centre's precise offset dx, dy is known
    struct StickyEntry { bool scene; uint16_t seen, disagree_gen, disagree; };
    static constexpr uint32_t kNoWord = 0xFFFFFFFFu;

    /// How many frames old a projection may be: kKeepFrames, plus the VBlanks of a slow frame (nothing drawn for 2 or
    /// more of them, as when a battle loads a Persona), which left its 3D unrecognised and its 2D stretched for a frame.
    uint16_t Keep() const { return uint16_t(kKeepFrames + (m_stall >= 2 && m_stall <= kMaxStall ? m_stall : 0)); }
    /// Vertex m is the midpoint (either rounding) of p and another projected vertex.
    bool Halfway(uint32_t p, uint32_t m) const {
        if (p == m) return false;
        for (int i = 0; i < 9; ++i) {
            const uint32_t x = 2 * m - p + uint32_t(i % 3) - 1, y = 2 * (m >> 16) - (p >> 16) + uint32_t(i / 3) - 1;
            if (Projected((x & 0xFFFF) | y << 16)) return true;
        }
        return false;
    }
    static uint32_t Key(uint32_t xy) { return (xy & 0x7FF) | ((xy >> 16) & 0x7FF) << 11; }
    // Precise vertices: a hash table probing kPrecWays slots. Direct-mapped, two live vertices hashing to one
    // slot (a few per frame) lost one's precision: its polygons fell back to native next to precise
    // neighbours, a crack / tile misalignment of up to half a pixel along their shared edges.
    static constexpr int kPrecCands = 4, kPrecGroups = 4;
    struct PrecCand { float x = 0, y = 0, w = 0; std::array<uint32_t, kPrecGroups> g{}; uint32_t ng = 0; };  // g: its last commands
    /// How far apart two vertices were projected: the closest pair of their recent commands (0: the same RTPT).
    static uint32_t Apart(const PrecCand& a, const PrecCand& b) {
        uint32_t d = UINT32_MAX;
        for (uint32_t i = 0; i < std::min<uint32_t>(a.ng, kPrecGroups); ++i)
            for (uint32_t j = 0; j < std::min<uint32_t>(b.ng, kPrecGroups); ++j)
                d = std::min(d, a.g[i] > b.g[j] ? a.g[i] - b.g[j] : b.g[j] - a.g[i]);
        return d;
    }
    struct PrecEntry { uint32_t key = 0; uint16_t gen = 0; uint8_t n = 0; PrecCand c[kPrecCands]; };  // newest last
    static constexpr uint32_t kPrecSlots = 1u << 16, kPrecWays = 8;
    static uint32_t Slot(uint32_t key) { return (key * 2654435761u) >> 16; }
    const PrecEntry* Live(uint32_t xy) const {
        if (m_prec.empty()) return nullptr;
        const uint32_t k = Key(xy);
        const PrecEntry& e = m_prec[Find(k)];
        return e.gen == 0 || e.n == 0 || e.key != k || uint16_t(m_gen - e.gen) > Keep() ? nullptr : &e;
    }
    static bool Usable(uint32_t xy, const PrecCand& c) { return c.w >= 0 && Inside(xy, c.x, c.y); }
    static bool Inside(uint32_t xy, float x, float y) {
        const float ix = float(int32_t((xy & 0x7FF) << 21) >> 21), iy = float(int32_t(((xy >> 16) & 0x7FF) << 21) >> 21);
        // the unrounded point lies up to 2 px from the pixel the GTE's own rounding gave (Gte::Rtp)
        return x >= ix - 2 && x < ix + 3 && y >= iy - 2 && y < iy + 3;
    }
    /// The slot of key: its entry, else (for a new one) a free or expired slot, else the oldest.
    uint32_t Find(uint32_t key) const {
        uint32_t best = Slot(key), best_age = 0;
        for (uint32_t i = 0; i < kPrecWays; ++i) {
            const uint32_t s = (Slot(key) + i) & (kPrecSlots - 1);
            const PrecEntry& e = m_prec[s];
            if (e.gen != 0 && e.key == key) return s;
            const uint32_t age = e.gen == 0 ? 0x10000u : uint16_t(m_gen - e.gen);
            if (age > best_age) best = s, best_age = age;
        }
        return best;
    }

    /// A 3D triangle sharing its first vertex with the previous one is a fan: a character's round shadow,
    /// whose centre is the projected point the character's sprites are placed at.
    void NoteFan(const uint32_t* xy, int32_t fx, int32_t fy, int n) {
        if (n != 3) {
            m_prev_tri = kNoWord;
            return;
        }
        const bool fan = xy[0] == m_prev_tri;
        if (fan && !m_in_fan) {
            if (m_fans.size() >= 64) m_fans.erase(m_fans.begin());
            float px, py, pw;
            const bool sub = Precise(xy[0], px, py, pw);
            m_fans.push_back({fx, fy, m_gen, sub, sub ? px - float(int32_t((xy[0] & 0x7FF) << 21) >> 21) : 0.f,
                              sub ? py - float(int32_t(((xy[0] >> 16) & 0x7FF) << 21) >> 21) : 0.f});
        }
        m_in_fan = fan;
        m_prev_tri = xy[0];
    }
    /// The newest recent shadow fan under a piece spanning lo..hi from top ylo, else fallback.
    int32_t FindFan(int32_t lo, int32_t hi, int32_t ylo, int32_t fallback) const {
        for (auto f = m_fans.rbegin(); f != m_fans.rend(); ++f) {
            if (uint16_t(m_gen - f->gen) > Keep()) break;
            if (f->x >= lo - kNear && f->x <= hi + kNear && f->y >= ylo && f->y <= ylo + 160) return f->x;
        }
        return fallback;
    }
    /// The scene/HUD decision for a texture: the stream's context unless it disagreed with the last one
    /// for kStickyFrames frames in a row (a texture unused for a second starts over).
    bool Sticky(uint32_t tex, bool context) {
        auto it = m_sticky.find(tex);
        if (it == m_sticky.end() || uint16_t(m_gen - it->second.seen) > kForget) {
            m_sticky[tex] = {context, m_gen, 0, 0};
            return context;
        }
        StickyEntry& e = it->second;
        e.seen = m_gen;
        if (context == e.scene) {
            e.disagree = 0;
        } else if (e.disagree_gen != m_gen) {
            e.disagree_gen = m_gen;
            if (++e.disagree >= kStickyFrames) e.scene = context, e.disagree = 0;
        }
        return e.scene;
    }
    void Uncertain(int32_t lo, int32_t hi, int32_t y) {
        if (!Fallback())
            PRM_LOG_WARN("WIDESCREEN", "frame " + std::to_string(m_frames) + ": 2D layer x " + std::to_string(lo) +
                                           ".." + std::to_string(hi) + " y " + std::to_string(y) +
                                           " is neither centred nor screen-anchored; showing 4:3");
        m_fallback = true, m_fallback_gen = m_gen;
    }

    int32_t m_num, m_den;
    std::vector<uint16_t> m_seen;  // 2048 x 2048 screen positions -> generation last projected (0 = never)
    uint16_t m_gen = 1, m_last_projection = 0, m_fallback_gen = 0;
    uint64_t m_frames = 0;
    uint16_t m_stall = kMaxStall + 1;  // VBlanks without a drawn primitive just before this one (4:3 tracker: never drawn)
    bool m_window = false; // the drawing area is a window inside this frame's 3D area, [m_x1_3d, m_x2_3d]
    int32_t m_x1_3d = 0, m_x2_3d = 0;
    bool m_drew = false;   // a primitive was drawn since the last VBlank
    bool m_any = false, m_fallback = false, m_kept = false;
    bool m_frame_3d = false;  // a 3D primitive was drawn since the last drawing environment
    bool m_scene = false;     // the last drawing command was 3D or a textured 2D sprite following one
    bool m_group = false;     // inside a scene sprite group (one character)
    bool m_overlay = false;   // inside a screen-anchored overlay run
    int32_t m_anchor = 0, m_group_lo = 0, m_group_hi = 0;
    bool m_anchor_sub = false;  // the group's anchor is a shadow centre with a known precise offset
    float m_anchor_dx = 0, m_anchor_dy = 0;
    bool m_sub = false;  // the last Squeeze2D was a scene sprite on a shadow whose precise centre is known
    std::array<int32_t, 4> m_piece{};  // last scene sprite piece: x lo, hi, y lo, hi
    uint32_t m_piece_tex = 0;
    uint32_t m_area = 0, m_area_3d = 0;  // drawing area top-left now / of the last 3D primitive
    uint16_t m_gen_3d = 0;
    bool m_away = false, m_back = false;  // the drawing area left / came back to the 3D's area since the 3D
    uint32_t m_group_clut = 0;
    uint32_t m_prev_tri = kNoWord;
    bool m_in_fan = false;
    std::vector<Fan> m_fans;
    std::unordered_map<uint32_t, StickyEntry> m_sticky;
    std::unordered_map<uint32_t, uint16_t> m_bg;   // texture -> generation last drawn as background
    std::unordered_set<uint32_t> m_hud;            // textures drawn as HUD (not back in the 3D's area)
    std::vector<PrecEntry> m_prec;  // empty = precision off
    uint32_t m_prec_auto = 0;       // NotePrecise without a command number
};

} // namespace personarm
