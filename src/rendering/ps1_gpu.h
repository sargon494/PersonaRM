#pragma once

#include <cstdint>
#include <vector>
#include <array>
#include <string>
#include "rendering/backdrop.h"
#include "loader/tim_parser.h"

namespace personarm {

class VramTextureHook;
class GlyphSpotter;
class Widescreen2D;
class StateIO;
class Ps1Gpu;

/// Display-only listener for a host GPU renderer (rendering/gpu_renderer.h). Never changes emulation.
class GpuDrawListener {
public:
    virtual ~GpuDrawListener() = default;
    /// Every complete GP0 packet, before it executes (the 1x VRAM still holds what it samples).
    /// Not called for polyline continuation words or upload/read data words.
    virtual void OnGp0(const Ps1Gpu& gpu, const uint32_t* words, size_t n) = 0;
    /// The 1x VRAM rect was just written outside the rasterizer: CPU upload, fill, TIM load, WriteVram,
    /// SetVram (the writes the scaled mirror nearest-upscales). Not called for 80h copies (see OnGp0).
    virtual void OnVramWrite(const Ps1Gpu& gpu, uint32_t x, uint32_t y, uint32_t w, uint32_t h) = 0;
    /// One line segment (a line packet or a polyline segment) as the rasterizer draws it: VRAM-space
    /// endpoints (drawing offset and widescreen squeeze applied), 24-bit colours.
    virtual void OnLine(const Ps1Gpu&, int32_t /*ax*/, int32_t /*ay*/, uint32_t /*ac*/, int32_t /*bx*/, int32_t /*by*/,
                        uint32_t /*bc*/, bool /*gouraud*/, bool /*semi*/) {}
    /// Widescreen: the polygon / rectangle of the last OnGp0 is drawn squeezed, with these VRAM-space X
    /// coordinates (polygon: one per vertex; rectangle: left edge and right edge + 1). exact: for a scene sprite
    /// (a character's pieces), the same X unrounded (cx + (x - cx) * num / den), else null.
    /// dy: with exact, a sub-pixel Y offset for it too (PGXP sprite on its shadow; 0 otherwise).
    virtual void OnSqueeze(const int32_t* /*x*/, int /*n*/, const float* /*exact*/, float /*dy*/ = 0) {}
    /// PGXP (Ps1Gpu::SetPrecision): the polygon of the last OnGp0 has these precise VRAM-space positions
    /// (drawing offset applied) and depths w (SZ3; 0: unknown), one per vertex. Only GTE-projected polygons
    /// whose every vertex is known; never for squeezed 2D.
    virtual void OnPrecise(const float* /*x*/, const float* /*y*/, const float* /*w*/, int /*n*/) {}
    /// Texture filtering (Ps1Gpu::SetTextureFilter): the polygon of the last OnGp0 is a textured 3D one, to be
    /// drawn with this filter mode in the high-resolution picture.
    virtual void OnTextureFilter(int /*mode*/) {}
    /// A display-start change logged as a flip (SetCommandLog on): the next segment starts drawing now.
    virtual void OnFlip(const Ps1Gpu&) {}
};

// ───────────────────────────────────────────────────────────────────────────
// PlayStation 1 GPU Hardware Dimensions & Standards
// ───────────────────────────────────────────────────────────────────────────

constexpr uint32_t PS1_VRAM_WIDTH  = 1024;
constexpr uint32_t PS1_VRAM_HEIGHT = 512;
constexpr size_t   PS1_VRAM_WORDS  = PS1_VRAM_WIDTH * PS1_VRAM_HEIGHT; // 1 MB (16-bit pixels)

enum class GpuDmaDirection : uint8_t {
    Off        = 0,
    Fifo       = 1,
    CpuToVram  = 2,
    VramToCpu  = 3
};

struct GpuDisplayArea {
    uint16_t x = 0;
    uint16_t y = 0;
    uint16_t width = 320;
    uint16_t height = 240;
    bool is_24bit = false;
    bool is_pal = false;
    bool is_interlaced = false;
};

struct GpuDrawingArea {
    int32_t x1 = 0;
    int32_t y1 = 0;
    int32_t x2 = 319;
    int32_t y2 = 239;
    int32_t offset_x = 0;
    int32_t offset_y = 0;
};

// ───────────────────────────────────────────────────────────────────────────
// Ps1Gpu Class — PS1 Hardware GPU & VRAM Emulator
// ───────────────────────────────────────────────────────────────────────────

class Ps1Gpu {
public:
    Ps1Gpu();
    ~Ps1Gpu() = default;

    void Reset();          // power-on: clears VRAM too
    void ResetRegisters(); // GP1(00h): keeps VRAM

    // Hardware Register Access (0x1F801810 / 0x1F801814)
    void WriteGP0(uint32_t word);
    void WriteGP1(uint32_t word);

    uint32_t ReadGP0();
    uint32_t ReadGPUSTAT() const;

    // VRAM direct access
    uint16_t ReadVram(uint32_t x, uint32_t y) const;
    void WriteVram(uint32_t x, uint32_t y, uint16_t pixel);

    // Direct texture injection into VRAM (from parsed TIM images)
    bool LoadTimToVram(const TimImage& tim);

    // Display Area
    const GpuDisplayArea& GetDisplayArea() const { return m_display; }
    const GpuDrawingArea& GetDrawingArea() const { return m_drawing; }

    // Render active display area into RGBA8888 buffer for output presentation
    void OutputFrameToRGBA(std::vector<uint32_t>& out_rgba, uint32_t& out_w, uint32_t& out_h) const;

    // Fast clear screen / fill VRAM rect
    void FillVramRect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color16);

    const std::vector<uint16_t>& GetVram() const { return m_vram; }
    void SetVram(const std::vector<uint16_t>& vram);
    /// GP0 polygon commands (20h-3Fh) executed since construction (boot instrumentation).
    uint64_t GetPolygonCount() const { return m_polygon_count; }

    /// Display-only capture for frame interpolation (rendering/frame_interp.h); null = off (default) and
    /// emulation is unaffected either way. Appends every executed GP0 packet except VRAM reads (C0h-DFh)
    /// as [n, w0..wn-1]; a CPU->VRAM upload (A0h) as one entry with its data words (the game overwrites
    /// font glyphs and other textures mid-frame, so a replay must upload them again in order);
    /// polyline continuation words as [1, w], and each display-start change
    /// (GP1 05h, a double-buffer flip) as [0, x | y << 16] followed by E1h-E6h packets for the current
    /// draw state, so every segment between two flips replays on its own.
    void SetCommandLog(std::vector<uint32_t>* log) { m_cmd_log = log; }
    /// VRAM at the latest logged flip: the picture it shows, and the state the next segment draws over.
    const std::vector<uint16_t>& GetFlipVram() const { return m_flip_vram; }
    /// GTE projection tracker for the command log; null = off (default). A polygon with 2 or more GTE
    /// vertices (3D, as Widescreen2D decides) gets a GP0 NOP entry [1, kLog3D] before its packet: the
    /// frame interpolator moves 3D only and leaves 2D (sprites, portraits, text) as drawn.
    void SetProjectionTracker(const Widescreen2D* t) { m_proj = t; }
    static constexpr uint32_t kLog3D = 0x00D30000u;
    static constexpr uint32_t kLogBackdrop = 0x00D30001u;  // the same for a smoothed backdrop tile: it moves, unfiltered
    /// PGXP-style precision (docs/PGXP.md), display only; null = off (default). Polygons whose every vertex
    /// the tracker knows precisely (Widescreen2D::Precise) go to the draw listener's OnPrecise, and with a
    /// command log get an entry [1 + 3n, kLogPrecise | n, then per vertex x, y, w] before their 3D tag
    /// (x, y: signed 24-bit, 1/kPreciseOne px, vertex-word space; w: SZ3).
    void SetPrecision(const Widescreen2D* t) { m_pgxp = t; }
    /// A replay GPU (frame interpolation's scratch): logged precise entries go to the listener's OnPrecise.
    void SetPrecisionReplay(bool on) { m_prec_replay = on; }
    static constexpr uint32_t kLogPrecise = 0x00B10000u;
    static constexpr int32_t kPreciseOne = 2048;

    /// Scaled polygons (CPU and host GPU renderer): the texels {u_lo, u_hi, v_lo, v_hi} the 1x raster can
    /// sample, which fine samples are clamped to. The far UV of a sprite or glyph (its last texel + 1, on
    /// the excluded right/bottom edge) is never sampled at 1x; a finer sample past the last pixel centre
    /// reached it and drew the next sprite cell's row or column (a thin line under feet and letters, cell
    /// outlines). Per axis: the vertex UV range, less one pixel's worth of texels (rounded) at the end the
    /// UV grows toward (by its larger screen gradient). Like DuckStation's UV limits, with the direction
    /// (mirrored sprites) and the 1x rounding (stretched textures reach their far texel).
    static void UvLimits(const int32_t* x, const int32_t* y, const int32_t* u, const int32_t* v, int n, int32_t lim[4]);

    /// Texture filtering, display only (high-resolution picture; the 1x VRAM is untouched): textured 3D polygons
    /// (tracker->Is3D; a replay GPU without one: the command log's 3D tags) are sampled smooth instead of nearest.
    /// kFilterSmooth: bilinear between the texels after the CLUT, inside the polygon's texel limits and the texture
    /// window, transparent texels left out (drawn where they cover under half); kFilterMip: also averaged over the
    /// pixel's footprint where the texture is minified. 2D (sprites, text, HUD) stays nearest. Off by default.
    static constexpr int kFilterOff = 0, kFilterSmooth = 1, kFilterMip = 2;
    static constexpr int kFilterGrow = 4;  // OnTextureFilter, with the mode: GrowsCutout
    static constexpr float kGrow = 2.25f;  // texels
    void SetTextureFilter(int mode, const Widescreen2D* tracker) { m_filter = mode, m_filter_trk = tracker; }

    /// Texture dump / replacement (rendering/vram_texture_hook.h); null = off (default), no effect on VRAM.
    void SetTextureHook(VramTextureHook* hook);

    /// Display-only internal resolution (1-4, default 1 = off, no extra work). The 1x VRAM stays the only
    /// thing the game sees (GPUREAD, copies, textures); a second (1024*s)x(512*s) VRAM mirrors it:
    /// polygons/rectangles are re-rasterized there at s x (finer edge and UV sampling, textures read from
    /// the 1x VRAM or the HD hook), lines and every CPU/FMV upload, fill and TIM load are nearest-upscaled,
    /// VRAM->VRAM copies copy the scaled pixels. Semi-transparency and the mask bit work on the scaled
    /// pixels; dithering uses the 1x pattern (scaled). Enabling it upscales the current VRAM.
    void SetResolutionScale(uint32_t scale);
    uint32_t GetResolutionScale() const { return m_scale; }
    /// Widescreen: squeeze 2D primitives (no GTE vertex) while a 3D scene is up (rendering/widescreen_2d.h).
    /// Null = off (default): drawing is unchanged.
    void SetWidescreen2D(Widescreen2D* ws) { m_ws2d = ws; }

    /// The scaled VRAM, row stride 1024*scale; empty at scale 1.
    const std::vector<uint16_t>& GetScaledVram() const { return m_vram_hi; }
    /// Save state: VRAM, registers, packet/transfer state (the scaled mirror is rebuilt on load).
    void Serialize(StateIO& io);

    /// Controller glyphs (rendering/controller_glyphs.h): told about every textured sprite; null = off (default).
    void SetGlyphSpotter(GlyphSpotter* g) { m_glyphs = g; }

    /// Host GPU renderer listener; null = off (default).
    void SetDrawListener(GpuDrawListener* l) { m_listener = l; }
    /// Display-only coverage (video.widescreen_edges, rendering/edge_fill.h), a byte per 1x VRAM pixel: what was
    /// drawn there since the last black fill (the game's screen clear). kDrawnScene: something opaque, an upload; kDrawnHud: widescreen HUD 2D on top; 0 = void, or only blended over (a fade or tint does not fill
    /// the void). Empty = off (default).
    static constexpr uint8_t kDrawnScene = 1, kDrawnHud = 2;
    void TrackDrawn() { m_drawn.assign(PS1_VRAM_WORDS, kDrawnScene); }
    void SetDrawn(const std::vector<uint8_t>& drawn) { m_drawn = drawn; }  // a replay GPU: goes with SetVram
    const std::vector<uint8_t>& GetDrawn() const { return m_drawn; }
    const std::vector<uint8_t>& GetFlipDrawn() const { return m_flip_drawn; }  // of GetFlipVram
    uint32_t GetTexpage() const { return m_texpage; }      // E1h bits 0-13
    uint32_t GetTexWindow() const { return m_texwindow; }  // E2h bits 0-19
    bool GetMaskSet() const { return m_mask_set; }
    bool GetMaskCheck() const { return m_mask_check; }

private:
    // One rasterizer vertex: VRAM-space position (drawing offset applied), 24-bit color, texcoord.
    struct Vertex {
        int32_t x = 0, y = 0;
        int32_t r = 0, g = 0, b = 0;
        int32_t u = 0, v = 0;
    };
    // Per-primitive render flags decoded from the GP0 command byte.
    struct DrawFlags {
        bool textured = false;
        bool raw = false;      // raw texture (no modulation)
        bool semi = false;     // semi-transparency requested
        bool hud = false;      // widescreen HUD 2D (TrackDrawn)
        bool dither = false;   // E1.9 and (gouraud or modulated texture)
        uint16_t clut = 0;     // CLUT attribute (X/16 in bits 0-5, Y in bits 6-14)
        bool uv_limit = false; // scaled polygon: fine samples clamped to the texels lim (UvLimits)
        int32_t lim[4] = {0, 255, 0, 255};
        bool grow = false;     // with filter: GrowsCutout
        int filter = 0;        // scaled pass: SetTextureFilter mode
        float grad[4] = {};    // kFilterMip: du/dx, dv/dx, du/dy, dv/dy in texels per target pixel
    };

    void ExecuteGP0Command();
    void ExecuteGP1Command(uint32_t word);
    static uint32_t Gp0CommandWords(uint8_t cmd);

    void DrawPolygon(uint8_t cmd);
    void DrawLineCommand(uint8_t cmd);
    void DrawRectangle(uint8_t cmd);
    // Raster target: the 1x VRAM (s = 1) or the scaled VRAM. Coordinates and UVs are in target units
    // (scaled: UV in 1/(256 s) texel steps).
    struct Target {
        uint16_t* px;
        int32_t s;
    };
    Target Vram1x() { return {m_vram.data(), 1}; }
    void DrawTriangle(const Target& t, const Vertex& a, const Vertex& b, const Vertex& c, bool gouraud,
                      const DrawFlags& f);
    void DrawLine(const Vertex& a, const Vertex& b, bool gouraud, bool semi);
    void DrawLineOn(const Target& t, const Vertex& a, const Vertex& b, bool gouraud, const DrawFlags& f);
    void PlotPixel(const Target& t, int32_t x, int32_t y, int32_t r, int32_t g, int32_t b,
                   int32_t u, int32_t v, const DrawFlags& f);
    void PlotSqueezed(int32_t x, int32_t y, int32_t r, int32_t g, int32_t b, int32_t u0, bool flip_x, int32_t v,
                      int32_t dx, int32_t w, int32_t dw, const DrawFlags& f);
    uint16_t FetchTexel(int32_t u, int32_t v, uint32_t fu, uint32_t fv, uint32_t s, uint16_t clut) const;
    bool FilteredTexel(int32_t s, int32_t u, int32_t v, const DrawFlags& f, int32_t t8[3], uint16_t& stp) const;
    void UpscaleRect(uint32_t x, uint32_t y, uint32_t w, uint32_t h);  // 1x rect -> scaled VRAM (nearest)
    Vertex ParseVertex(uint32_t xy_word, uint32_t color_word) const;
    void UpdateStatDrawBits();

    // E1h draw mode (bits 0-13), E2h texture window (bits 0-19), E6h mask settings
    uint32_t m_texpage = 0;
    uint32_t m_texwindow = 0;
    bool m_mask_set = false;
    bool m_mask_check = false;
    uint64_t m_polygon_count = 0;
    std::vector<uint32_t>* m_cmd_log = nullptr;
    std::vector<uint16_t> m_flip_vram;
    VramTextureHook* m_hook = nullptr;
    GlyphSpotter* m_glyphs = nullptr;
    Widescreen2D* m_ws2d = nullptr;
    const Widescreen2D* m_proj = nullptr;
    const Widescreen2D* m_pgxp = nullptr;
    bool m_prec_replay = false;
    int m_filter = 0;
    const Widescreen2D* m_filter_trk = nullptr;
    bool m_tag3d = false;  // replay: the command log's 3D tag for the next polygon
    int m_prec_n = 0, m_prec_left = 0;  // replay: vertices of the precise entry being read, its words left
    bool m_prec_ready = false;          // replay: a whole precise entry for the next polygon
    uint32_t m_prec_words[12] = {};
    // PGXP: this picture's character shadows (fan centre word, its precise point), for SpriteShift
    struct SpriteFan { uint32_t word; float x, y; };
    std::vector<SpriteFan> m_sprite_fans;
    struct Held { int32_t x, y, w, h, num = 1, den = 1; };  // a window's picture in VRAM, as the game sizes it
    std::vector<Held> m_held;
    bool HeldWindow();
    bool GrowsCutout();
    bool m_grow_known = false, m_grow_on = false;
    BackdropSmoother m_backdrop;
    uint32_t m_fan_prev = 0xFFFFFFFFu;  // first vertex of the last precise triangle
    bool SpriteShift(const uint32_t* xy, float& dx, float& dy) const;
    GpuDrawListener* m_listener = nullptr;
    void LogWords(const uint32_t* w, size_t n) {
        m_cmd_log->push_back(static_cast<uint32_t>(n));
        m_cmd_log->insert(m_cmd_log->end(), w, w + n);
    }
    size_t m_log_upload = SIZE_MAX;  // command log: header index of the A0h entry its data words extend

    // Polyline (GP0 48h-4Fh / 58h-5Fh) streaming state
    bool m_in_polyline = false;
    bool m_polyline_gouraud = false;
    bool m_polyline_semi = false;
    Vertex m_polyline_last;
    uint32_t m_polyline_pending_color = 0;
    bool m_polyline_have_color = false;
    int32_t m_polyline_cx = INT32_MIN;  // widescreen: centre the polyline's 2D vertices are squeezed around (or kNone)
    // Widescreen squeeze of the current 2D primitive (factor num/den), and a replay's recorded squeeze (below).
    int32_t m_sq_num = 1, m_sq_den = 1, m_sq_cx = 0;
    /// x squeezed around the last Squeeze's centre, unrounded.
    float SqueezedExact(int32_t x) const { return float(m_sq_cx) + float(x - m_sq_cx) * float(m_sq_num) / float(m_sq_den); }
    bool m_sq_hud = false;  // the squeezed primitive is HUD, not a scene sprite
    bool m_sq_sub = false;  // PGXP: the squeezed polygon is a scene sprite moved by its shadow's sub-pixel offset
    float m_sq_dx = 0, m_sq_dy = 0;
    int32_t m_rsq_off = 0, m_rsq_num = 1, m_rsq_den = 1;
    int m_rsq_words = 0;
    bool m_rsq_ready = false, m_rsq_keep = false, m_rsq_sub = false;
    float m_rsq_dx = 0, m_rsq_dy = 0;
    /// Squeezes x[0..n) of a 2D primitive (returns the centre, or Widescreen2D::kNone). Live: Widescreen2D
    /// decides and the command log gets the decision as a GP0 NOP entry [3, 00AB0000h, centre - x[0]
    /// | kept width << 16, num | den << 12] before the primitive's packet; a replay (no Widescreen2D) applies that entry to its
    /// (lerped) vertices, so interpolated pictures keep 2D at 4:3 too. A polygon moved by its shadow's sub-pixel
    /// offset (PGXP, m_sq_sub) logs [5, 00AB0001h, the same two words, dx, dy] (signed 24-bit, 1/kPreciseOne px).
    int32_t Squeeze(const uint32_t* xy, int32_t* x, const int32_t* y, int n, bool textured, bool semi, uint32_t tex);

    // VRAM to CPU (C0h) transfer state
    uint32_t m_read_x = 0, m_read_y = 0, m_read_w = 0, m_read_h = 0;
    uint32_t m_read_cur_x = 0, m_read_cur_y = 0;
    uint32_t m_read_words_left = 0;
    uint32_t m_gpuread_latch = 0;

    // 1 MB VRAM (1024x512 16-bit pixels in RGB 1:5:5:5)
    std::vector<uint16_t> m_vram;
    std::vector<uint8_t> m_drawn, m_flip_drawn;  // TrackDrawn
    uint32_t m_scale = 1;
    std::vector<uint16_t> m_vram_hi;  // display-only scaled mirror (SetResolutionScale)

    // Display & Drawing state
    GpuDisplayArea m_display;
    GpuDrawingArea m_drawing;

    // GPU Status Flags
    uint32_t m_gpustat = 0x14802000;
    bool m_display_disabled = false;
    GpuDmaDirection m_dma_direction = GpuDmaDirection::Off;

    // Command FIFO & Packet assembly
    std::vector<uint32_t> m_gp0_packet;
    uint32_t m_gp0_words_remaining = 0;

    // CPU to VRAM transfer state
    bool m_in_vram_transfer = false;
    uint16_t m_transfer_x = 0;
    uint16_t m_transfer_y = 0;
    uint16_t m_transfer_w = 0;
    uint16_t m_transfer_h = 0;
    uint32_t m_transfer_cur_x = 0;
    uint32_t m_transfer_cur_y = 0;
    uint32_t m_transfer_words_left = 0;
};

} // namespace personarm

