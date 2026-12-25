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
/// One pixel as 0xAABBGGRR and back.
uint32_t DecodeColor(Color c, const uint8_t* p);
void EncodeColor(Color c, uint32_t rgba, uint8_t* p);

/// Byte offset of pixel (x, y) in a buffer tiled in 8x8 Morton-ordered tiles, `width` pixels wide.
uint32_t TiledOffset(uint32_t x, uint32_t y, uint32_t width, uint32_t bytes_per_pixel);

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
    explicit Pica(Host host) : host_(std::move(host)) { Reset(); }
    void Reset();

    /// Runs a command list (GX ProcessCommandList), following its jumps to other buffers.
    void RunList(uint32_t paddr, uint32_t size);
    /// Writes one internal register as a command list would, `mask` picking its bytes.
    void WriteRegister(uint32_t id, uint32_t value, uint32_t mask = 0xF);

    // the engines GSP drives (GX MemoryFill, DisplayTransfer, TextureCopy)
    void MemoryFill(uint32_t start, uint32_t end, uint32_t value, uint32_t control);
    void DisplayTransfer(uint32_t in, uint32_t out, uint32_t in_size, uint32_t out_size, uint32_t flags);
    void TextureCopy(uint32_t in, uint32_t out, uint32_t size, uint32_t in_gap, uint32_t out_gap);

    uint32_t regs[0x300] = {};
    ShaderUnit vs;
    Stats stats;
    /// Debugging: called for each texture a draw binds (physical address, size, format, its bytes).
    std::function<void(uint32_t paddr, int w, int h, uint32_t format, const uint8_t* data)> on_texture;

private:
    struct Vertex { float pos[4], color[4], uv[3][2], uv0w; };
    void Draw(bool indexed);
    void LoadVertex(uint32_t index, float in[16][4]);
    void Shade(const float attrs[16][4], Vertex* v);
    void Assemble(const Vertex& v);
    void Triangle(const Vertex& a, const Vertex& b, const Vertex& c);
    void Rasterize(const Vertex* v);
    struct Texture { const uint8_t* data = nullptr; int w = 0, h = 0; uint32_t format = 0, params = 0, border = 0; };
    Texture Bind(int unit);  // a texture unit's texture, read once per triangle
    static uint32_t Sample(const Texture& t, float s, float v);
    void FixedAttribute(uint32_t word);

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
