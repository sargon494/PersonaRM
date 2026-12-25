#pragma once

// The 3DS GPU (PICA200) in software, enough for SMT IV's title screen: docs/CTR_GPU.md. The command-list decoder
// writes the internal registers and runs draws: vertex arrays or immediate vertices through the vertex shader
// interpreter, triangles clipped, set on the screen and filled, each pixel textured, combined (TEV), alpha and
// depth tested and blended into the color buffer in guest memory. Register numbers and formats from 3dbrew.org
// ("GPU/Internal Registers", "GPU/Shader Instruction Set"); behaviour checked against Zakuro's software rasterizer
// (crates/zakuro-gpu; Copyright (c) fearkov, MIT, see THIRD_PARTY_NOTICES.md).
//
// Everything here works on physical addresses through Host, so it runs without the rest of the runtime (tests).

#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace personarm::ctr::gpu {

using Vec4 = float[4];

/// A 24-bit PICA float (1 sign, 7 exponent, 16 mantissa bits) as a host float.
float F24(uint32_t raw);

/// Pixel formats of color buffers, display transfers and the screens. Color buffers number them RGBA8, RGB8,
/// RGB5A1, RGB565, RGBA4; transfers and screens swap the middle two (ScreenFormat).
enum class Color { RGBA8, RGB8, RGB5A1, RGB565, RGBA4 };
Color ScreenFormat(uint32_t raw);
Color BufferFormat(uint32_t raw);
int BytesPerPixel(Color c);
// small helpers of the formats below, inline as the rasterizer calls them for every pixel
namespace format {
inline uint32_t E4(uint32_t v) { return v * 17; }
inline uint32_t E5(uint32_t v) { return (v << 3) | (v >> 2); }
inline uint32_t E6(uint32_t v) { return (v << 2) | (v >> 4); }
inline uint32_t Rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return r | g << 8 | b << 16 | a << 24; }
inline uint16_t U16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
/// Interleaves the low three bits of x and y: the texel's place in its 8x8 tile.
inline uint32_t Morton(uint32_t x, uint32_t y) {
    return (x & 1) | (y & 1) << 1 | (x & 2) << 1 | (y & 2) << 2 | (x & 4) << 2 | (y & 4) << 3;
}
} // namespace format

/// One pixel as 0xAABBGGRR and back.
inline uint32_t DecodeColor(Color c, const uint8_t* p) {
    using namespace format;
    switch (c) {
    case Color::RGBA8: return Rgba(p[3], p[2], p[1], p[0]);
    case Color::RGB8: return Rgba(p[2], p[1], p[0], 255);
    case Color::RGB565: { const uint32_t v = U16(p); return Rgba(E5(v >> 11), E6(v >> 5 & 0x3F), E5(v & 0x1F), 255); }
    case Color::RGB5A1: { const uint32_t v = U16(p); return Rgba(E5(v >> 11), E5(v >> 6 & 0x1F), E5(v >> 1 & 0x1F), v & 1 ? 255 : 0); }
    case Color::RGBA4: { const uint32_t v = U16(p); return Rgba(E4(v >> 12), E4(v >> 8 & 0xF), E4(v >> 4 & 0xF), E4(v & 0xF)); }
    }
    return 0;
}
inline void EncodeColor(Color c, uint32_t rgba, uint8_t* p) {
    const uint32_t r = rgba & 0xFF, g = rgba >> 8 & 0xFF, b = rgba >> 16 & 0xFF, a = rgba >> 24;
    uint32_t v = 0;
    switch (c) {
    case Color::RGBA8: p[0] = uint8_t(a); p[1] = uint8_t(b); p[2] = uint8_t(g); p[3] = uint8_t(r); return;
    case Color::RGB8: p[0] = uint8_t(b); p[1] = uint8_t(g); p[2] = uint8_t(r); return;
    case Color::RGB565: v = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3; break;
    case Color::RGB5A1: v = (r >> 3) << 11 | (g >> 3) << 6 | (b >> 3) << 1 | a >> 7; break;
    case Color::RGBA4: v = (r >> 4) << 12 | (g >> 4) << 8 | (b >> 4) << 4 | a >> 4; break;
    }
    p[0] = uint8_t(v);
    p[1] = uint8_t(v >> 8);
}

/// Byte offset of pixel (x, y) in a buffer tiled in 8x8 Morton-ordered tiles, `width` pixels wide.
inline uint32_t TiledOffset(uint32_t x, uint32_t y, uint32_t width, uint32_t bytes_per_pixel) {
    return ((y >> 3) * (width >> 3) * 64 + (x >> 3) * 64 + format::Morton(x, y)) * bytes_per_pixel;
}

/// Texture formats (GPUREG_TEXUNITi_TYPE).
enum TexFormat : uint32_t { RGBA8, RGB8, RGB5A1, RGB565, RGBA4, IA8, HILO8, I8, A8, IA4, I4, A4, ETC1, ETC1A4 };
/// Bits per texel of a format (ETC1 4, ETC1A4 8), 0 for one that does not exist.
int TexelBits(uint32_t format);
/// Texel (x, y) of a tiled texture `width` texels wide, rows counted as stored (from the bottom), as 0xAABBGGRR.
uint32_t DecodeTexel(uint32_t format, const uint8_t* data, uint32_t width, uint32_t x, uint32_t y);

/// One shader unit's program and uniforms.
struct ShaderUnit {
    uint32_t code[512] = {}, swizzle[128] = {};
    float f[96][4] = {};
    uint8_t i[4][4] = {};
    uint16_t b = 0;
    // upload cursors
    uint32_t code_at = 0, swizzle_at = 0, uniform_at = 0, uniform_words = 0;
    bool uniform_f32 = false;
    uint32_t staging[4] = {};
};

/// Runs a vertex shader from `entry` on inputs v0..v15, writing outputs o0..o15. False when it ran too long.
bool RunShader(const ShaderUnit& s, uint32_t entry, const float in[16][4], float out[16][4]);

/// Reaches guest memory: the host bytes of [paddr, paddr + size), or null when they are not all in one memory.
using Host = std::function<uint8_t*(uint32_t paddr, uint32_t size)>;

/// What the draws touched, for --gpu-stats and the tests.
struct Stats {
    uint64_t lists = 0, draws = 0, triangles = 0, pixels = 0, fills = 0, transfers = 0, copies = 0;
    uint32_t texture_formats = 0;  // bit per format sampled
    uint32_t unknown = 0;          // draws skipped for something not implemented (geometry shaders)
};

class Pica {
public:
    explicit Pica(Host host);
    ~Pica();
    void Reset();

    /// Runs a command list (GX ProcessCommandList), following its jumps to other buffers.
    void RunList(uint32_t paddr, uint32_t size);
    /// Writes one internal register as a command list would, `mask` picking its bytes.
    void WriteRegister(uint32_t id, uint32_t value, uint32_t mask = 0xF) { ++generation_; Write(id, value, mask); }

    // the engines GSP drives (GX MemoryFill, DisplayTransfer, TextureCopy)
    void MemoryFill(uint32_t start, uint32_t end, uint32_t value, uint32_t control);
    void DisplayTransfer(uint32_t in, uint32_t out, uint32_t in_size, uint32_t out_size, uint32_t flags);
    void TextureCopy(uint32_t in, uint32_t out, uint32_t size, uint32_t in_gap, uint32_t out_gap);

    uint32_t regs[0x300] = {};
    ShaderUnit vs;
    Stats stats;
    /// Draws are counted but not drawn (personarm_ctr run --fast-until: getting to a late scene quickly).
    bool skip_draws = false;
    /// Debugging: called for each texture a draw binds (physical address, size, format, its bytes).
    std::function<void(uint32_t paddr, int w, int h, uint32_t format, const uint8_t* data)> on_texture;
    /// A texture drawn in place of one the game binds (an HD pack, texture_pack.h): its own size, rows as `texels`.
    struct Replacement { std::vector<uint32_t> texels; int w = 0, h = 0; };
    /// Asked once each time a texture is decoded anew (its bytes changed): the bytes as stored and the decoded
    /// texels; returns the texture to sample instead, kept alive by the caller, or null.
    std::function<const Replacement*(uint32_t format, int w, int h, const uint8_t* data, const uint32_t* texels)> replace_texture;

private:
    struct Vertex { float pos[4], color[4], uv[3][2], uv0w; };
    void Draw(bool indexed);
    void LoadVertex(uint32_t index, float in[16][4]) const;
    bool Shade(const float attrs[16][4], Vertex* v) const;  // false when the shader ran too long
    void Assemble(const Vertex& v);
    void Triangle(const Vertex& a, const Vertex& b, const Vertex& c);
    void Rasterize(const Vertex* v);
    struct Texture { const uint32_t* texels = nullptr; int w = 0, h = 0; uint32_t params = 0, border = 0; };
    Texture Bind(int unit);  // a texture unit's texture, read once per triangle
    static uint32_t Sample(const Texture& t, float s, float v);
    void FixedAttribute(uint32_t word);
    void Write(uint32_t id, uint32_t value, uint32_t mask);

    /// Textures decoded once, kept while their bytes stay the same: compared again in each command list (the CPU
    /// and the other engines write memory only between lists) and after a draw wrote over them.
    struct Decoded { std::vector<uint8_t> raw; std::vector<uint32_t> texels; uint32_t paddr = 0; uint64_t checked = 0; const Replacement* hd = nullptr; };
    std::unordered_map<uint64_t, Decoded> decoded_;
    uint64_t generation_ = 1;
    struct Pool;
    std::unique_ptr<Pool> pool_;  // made at the first big triangle

    Host host_;
    float fixed_[16][4] = {};
    uint32_t fixed_words_[3] = {}, fixed_count_ = 0, immediate_count_ = 0;
    float immediate_[16][4] = {};
    Vertex strip_[2]{};
    int strip_count_ = 0, strip_slot_ = 0, list_count_ = 0;
    Vertex list_[3]{};
    uint32_t jump_addr_ = 0, jump_size_ = 0;
    bool jump_ = false;
};

} // namespace personarm::ctr::gpu
