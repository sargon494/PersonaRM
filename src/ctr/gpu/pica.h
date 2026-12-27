#pragma once

// The 3DS GPU (PICA200) in software, enough for SMT IV's title screen: docs/CTR_GPU.md. The command-list decoder
// writes the internal registers and runs draws: vertex arrays or immediate vertices through the vertex shader
// interpreter, triangles clipped, set on the screen and filled, each pixel textured, combined (TEV), alpha and
// depth tested and blended into the color buffer in guest memory. Register numbers and formats from 3dbrew.org
// ("GPU/Internal Registers", "GPU/Shader Instruction Set"); behaviour checked against Zakuro's software rasterizer
// (crates/zakuro-gpu; Copyright (c) fearkov, MIT, see THIRD_PARTY_NOTICES.md).
//
// Everything here works on physical addresses through Host, so it runs without the rest of the runtime (tests).

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace personarm::ctr {
class StateIo;
}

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

/// Mipmaps (3dbrew "GPU/Internal Registers", GPUREG_TEXUNITi_LOD; sampled as OpenGL does). The levels follow the
/// first in memory, each half as wide and high; a cube map's faces each have their own. Tiled 8x8, so none is smaller.
/// The levels a texture of w x h has under LOD register `reg` (max level in bits 16-19), the first included.
inline int TextureLevels(int w, int h, uint32_t reg) {
    int n = 1;
    while (n <= int(reg >> 16 & 0xF) && (w >> n) >= 8 && (h >> n) >= 8) ++n;
    return n;
}
/// Texels before level `level` of a w x h texture (times the bits per texel / 8 its bytes).
inline size_t TextureLevelOffset(int w, int h, int level) {
    size_t n = 0;
    for (int k = 0; k < level; ++k) n += size_t(w >> k) * size_t(h >> k);
    return n;
}
/// The level of detail of a pixel whose footprint is `rho` texels across, with the bias (bits 0-12, fixed 1.4.8):
/// above 0 the texture is minified.
inline float TextureLod(float rho, uint32_t reg) {
    return std::log2(std::max(rho, 1e-6f)) + float(int32_t(reg << 19) >> 19) / 256;
}
/// That level of detail clamped between the min (bits 24-27) and max (16-19) levels and the levels there are.
inline float TextureLevel(float lod, uint32_t reg, int levels) {
    const float hi = std::min(float(reg >> 16 & 0xF), float(levels - 1)), lo = std::min(float(reg >> 24 & 0xF), hi);
    return std::clamp(lod, lo, hi);
}

/// Texture unit 0's types (GPUREG_TEXUNIT0_PARAM bits 28-30); units 1 and 2 are always 2D.
enum TexType : uint32_t { kTex2D, kTexCube, kTexShadow2D, kTexProjection, kTexShadowCube, kTexDisabled };
/// The cube map face (0 +x, 1 -x, 2 +y, 3 -y, 4 +z, 5 -z) direction (u, v, w) points at, the coordinates (s, t) on it
/// (0..1) and the size of its largest component (a shadow cube's depth). Faces in the order of their addresses.
int CubeFace(float u, float v, float w, float* s, float* t, float* major);
/// A shadow texture's texel (RGBA8 as a shadow pass leaves it: depth in alpha, blue, green from the top byte, density
/// in red) against a fragment's depth (24 bits): the density where nothing nearer was drawn, 0 in the shadow.
inline uint32_t ShadowTest(uint32_t texel, int64_t z) {
    const int64_t ref = int64_t(texel >> 24) << 16 | int64_t(texel >> 16 & 0xFF) << 8 | int64_t(texel >> 8 & 0xFF);
    return ref >= z ? texel & 0xFF : 0;
}
/// A shadow pass's pixel (fragment operation mode 3) into the 4 bytes of the color buffer at `p`: the nearest depth
/// (24 bits, top byte first), and the lowest density, attenuated by GPUREG_SHADOW `reg` (constant, linear).
void ShadowWrite(uint8_t* p, uint32_t depth, uint32_t density, uint32_t reg);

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

/// A shader register file in one piece: v0-v15 at 0, r0-r15 at 0x10, c0-c95 at 0x20, o0-o15 at kShaderOut.
constexpr int kShaderOut = 0x80, kShaderRegs = 0x90;

/// Registers as kShaderRegs above for kShaderLanes vertices: r[register][component][lane]. c0-c95 the same in every lane.
constexpr int kShaderLanes = 8;
struct ShaderBatch { float r[kShaderRegs][4][kShaderLanes]; };

/// A shader unit's program decoded for running many vertices (shader.cpp); RunShader in steps.
class ShaderProgram {
public:
    /// Decodes the unit's code and swizzles, unless they are the ones decoded last.
    void Load(const ShaderUnit& s);
    /// Runs from `entry` over `r` (kShaderRegs registers: inputs, zeroed temporaries, the uniforms and outputs
    /// filled by the caller), with the unit's integer and boolean uniforms. False when it ran too long.
    bool Run(const ShaderUnit& s, uint32_t entry, float (*r)[4]) const;
    /// Run for kShaderLanes vertices at once; false when they could not run together (Run each of them instead).
    bool RunBatch(const ShaderUnit& s, uint32_t entry, ShaderBatch& b) const;

private:
    struct Op {
        uint32_t w = 0;           // the instruction word (flow control reads its fields as it runs)
        uint8_t kind = 0;         // the opcode, its inverted forms folded in, or kMad / kBad
        uint8_t dest = 0, mask = 0, idx = 0, rel = 3;  // rel: the source the address register moves, 3 none
        uint8_t src[3] = {}, neg[3] = {}, sel[3][4] = {};
    };
    Op ops_[512];
    uint32_t code_[512] = {}, swizzle_[128] = {};
    bool valid_ = false;
};

/// A PICA float with the given mantissa and exponent widths, whose zero exponent is just the smallest one.
float PicaFloat(uint32_t bits, uint32_t mantissa, uint32_t exponent);

/// Fragment lighting's lookup tables (lighting.cpp): 24 of 256 entries, each a value and the step to the next.
struct LightTables {
    float entries[24][256][2] = {};
    uint64_t version = 0;  // counts the writes, for a host GPU's copy
    /// A write to the table data registers (0x1C8-0x1CF): into the entry the index register names, which moves on.
    void Write(uint32_t* regs, uint32_t value);
    float Lookup(int table, uint8_t entry, float delta) const { return entries[table][entry][0] + entries[table][entry][1] * delta; }
};

/// The fragment lighting of a draw, decoded from the registers once (lighting.cpp).
struct Lighting {
    struct Lookup { bool on = false; uint32_t input = 0; bool absolute = true; float scale = 1; };
    struct Light {
        std::array<float, 3> specular0{}, specular1{}, diffuse{}, ambient{}, position{}, direction{}, spot{};
        bool directional = false, two_sided = false, geometric0 = false, geometric1 = false, distance = false, spotlight = false, shadowed = false;
        bool half = false;  // something of this light's reads the half vector
        float bias = 0, scale = 0;
        int number = 0;
    };
    Light lights[8];
    int count = 0;
    uint32_t config = 0, bump = 0;
    int bump_unit = 0, shadow_unit = 0;
    bool bump_rebuild = false, shadow = false, shadow_invert = false, shadow_primary = false, shadow_secondary = false, shadow_alpha = false;
    Lookup d0, d1, fresnel, reflect[3], spotlight;
    bool fresnel_primary = false, fresnel_secondary = false, clamp_highlights = false, needs_half = false, needs_view = false;
    std::array<float, 3> global_ambient{};
    /// False when lighting is off.
    bool Read(const uint32_t* regs);
    /// The primary (diffuse) and secondary (specular) fragment colors, 0..1, of a pixel whose surface quaternion and
    /// view vector the vertices interpolated; tex is what texture units 0-3 sampled there (0..1).
    /// `normal`, when given, is the surface normal Normal() made from the quaternion (no bump map): the same for
    /// every pixel of a triangle whose corners share their quaternion, so worked out once.
    void Shade(const LightTables& t, const float quat[4], const float view[3], const float tex[4][4], float primary[4], float secondary[4],
               const float* normal = nullptr) const;
    /// The surface normal (0, 0, 1) turned by the quaternion, normalised first, as Shade works it out without a bump map.
    static void Normal(const float quat[4], float normal[3]);
};

/// Reaches guest memory: the host bytes of [paddr, paddr + size), or null when they are not all in one memory.
using Host = std::function<uint8_t*(uint32_t paddr, uint32_t size)>;

/// What the draws touched, for --gpu-stats and the tests.
struct Stats {
    uint64_t lists = 0, draws = 0, triangles = 0, pixels = 0, fills = 0, transfers = 0, copies = 0, skipped = 0;  // skipped: pictures
    uint64_t mipmapped = 0;  // draws a texture of which has mip levels or its own min filter (2D)
    uint64_t refused = 0, stale = 0;  // screen swaps refused (TakeSkipped), and let through to a skipped picture's buffer
    uint32_t texture_formats = 0;  // bit per format sampled
    uint32_t unknown = 0;          // draws skipped for something not implemented (geometry shaders)
    uint32_t missing = 0;          // kMissing... bits: features draws asked for that are not drawn yet
};
/// Stats::missing bits, named by MissingNames.
enum : uint32_t {
    kMissingLighting = 1, kMissingFog = 2, kMissingGas = 4, kMissingStencil = 8, kMissingProcTex = 16,
    kMissingTexType = 32, kMissingLogicOp = 64, kMissingGeometry = 128, kMissingShaderLimit = 256,
};
/// "lighting fog ..." for the bits set, "" for none.
std::string MissingNames(uint32_t bits);

class Pica;
/// One vertex as the vertex shader leaves it: clip position, color, three texture coordinate sets, the w of set 0
/// (projected textures), and the surface quaternion and view vector fragment lighting reads.
struct Vertex { float pos[4], color[4], uv[3][2], uv0w, quat[4], view[3]; };
/// A texture unit's texture as the rasterizer samples it: upright texels (row 0 first), its parameters, and `id`,
/// new each time it is decoded anew (a host GPU's cache key).
/// A texture as sampled: decoded texels, or (gpu set, texels null) a buffer the host GPU drew, sampled there.
/// `levels` mip levels one after the other (TextureLevelOffset; a cube map's six faces stacked in each), `lod` the unit's
/// GPUREG_TEXUNITi_LOD.
struct BoundTexture {
    static constexpr uint64_t kReplaced = 1ull << 63;  // id bit: the texels are an HD pack's replacement
    const uint32_t* texels = nullptr; int w = 0, h = 0; uint32_t params = 0, border = 0; uint64_t id = 0; const void* gpu = nullptr;
    int levels = 1; uint32_t lod = 0;
};

/// Draws in place of the software pixel loop (a host GPU, pica_gpu.h). The command lists, vertex shader, clipping and
/// culling stay in Pica, which hands each triangle on; the backend keeps its own copies of color and depth buffers
/// and writes them back to guest memory when something on the CPU side reads them (Sync).
class Backend {
public:
    virtual ~Backend() = default;
    /// A triangle the rasterizer would fill: its corners as shaded, and on the window (x and y in pixels with y up
    /// from the bottom of the buffer as Pica sets them, z/w, 1/w). Pica::state_dirty says the registers changed.
    virtual void Triangle(Pica& p, const Vertex* v, const float win[3][4]) = 0;
    /// Before the CPU side reads or partly writes [addr, addr + size): copies newer than memory are written back.
    /// True when memory changed.
    virtual bool Sync(uint32_t addr, uint32_t size) = 0;
    /// After [addr, addr + size) was written outside the backend: its copies of those bytes are out of date.
    virtual void Written(uint32_t addr, uint32_t size) = 0;
    /// The GSP engines. Fill runs before the memory is filled (a copy the fill covers is cleared in place).
    /// Transfer returns true when it did the whole display transfer itself, keeping the result on the GPU.
    virtual void Fill(Pica& p, uint32_t start, uint32_t end, uint32_t value, uint32_t control) = 0;
    virtual bool Transfer(Pica& p, uint32_t in, uint32_t out, uint32_t in_size, uint32_t out_size, uint32_t flags) = 0;
    /// A texture copy done whole on the GPU (true), else Pica copies in memory.
    virtual bool Copy(Pica& p, uint32_t in, uint32_t out, uint32_t size, uint32_t in_gap, uint32_t out_gap) = 0;
    /// A texture the GPU drew and memory does not have yet: sampled there (true, t->gpu set), not read back.
    virtual bool DrawnTexture(uint32_t addr, uint32_t format, BoundTexture* t) = 0;
};

class Pica {
public:
    explicit Pica(Host host);
    ~Pica();
    void Reset();
    /// Save states (src/ctr/state.h): the registers, the shader unit and the tables, a draw in progress. Loading
    /// forgets the decoded textures; a backend must be told memory changed (Wrote).
    void Serialize(StateIo& io);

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
    /// Draws are counted but not drawn, nor pictures transferred to the screens (personarm_ctr run --fast-until:
    /// getting to a late scene quickly).
    bool skip_draws = false;
    /// Frame skipping: asked at each picture's transfer to a screen whether the next one is drawn (false) or
    /// skipped (true): its draws and its transfers, so the screen keeps the last one. A window behind time uses it.
    /// Transfers into tiled buffers (bloom's smaller copies) are part of a picture: skipped or not with it.
    std::function<bool()> skip_picture;
    /// True, once, for a screen buffer whose last picture was skipped (it holds an older picture, or none yet): the
    /// screen swapping to it keeps showing the buffer it has. Never more than two swaps in a row: a picture the game
    /// put there some other way (a fill, the CPU) is not held back for good.
    bool TakeSkipped(uint32_t paddr);
    /// Debugging: called for each texture a draw binds (physical address, size, format, its bytes).
    std::function<void(uint32_t paddr, int w, int h, uint32_t format, const uint8_t* data)> on_texture;
    /// A texture drawn in place of one the game binds (an HD pack, texture_pack.h): its own size, rows as `texels`.
    /// `ready` false while it is still being read (on another thread, which fills texels, w and h before setting
    /// it): the original is drawn until then.
    struct Replacement { std::vector<uint32_t> texels; int w = 0, h = 0; std::atomic<bool> ready{true}; };
    /// Asked once each time a texture is decoded anew (its bytes changed): the bytes as stored and the decoded
    /// texels; returns the texture to sample instead, kept alive by the caller, or null.
    std::function<const Replacement*(uint32_t format, int w, int h, const uint8_t* data, const uint32_t* texels)> replace_texture;

    /// Draws on a host GPU instead of in software when set (owned by the caller).
    Backend* backend = nullptr;
    /// A register the pixel stage reads was written since the backend last looked (it clears this).
    bool state_dirty = true;
    /// A texture unit's texture, decoded (cached) from guest memory; for the backend. A draw binds its enabled units
    /// in order, 0 to 2: the texels stay alive until the next draw's first unit is bound.
    BoundTexture Bind(int unit);
    /// Writes back what the backend holds newer than memory over [addr, addr + size), before the CPU reads it.
    void SyncMemory(uint32_t addr, uint32_t size);
    void Invalidate(uint32_t addr, uint32_t size);  // decoded textures over these bytes are compared again

    /// y2r:u wrote a movie picture, w x h in `format` (as a texture's), at `paddr`, for a host GPU to enlarge smoothly
    /// (MovieAt). Drawing only; not part of a save state.
    void MoviePicture(uint32_t paddr, uint32_t format, int w, int h);
    /// Whether texture unit `unit`'s texture starts with such a picture (at its address, in its format, no larger): its size.
    bool MovieAt(int unit, int* w, int* h) const;
    /// Memory [addr, addr + size) was written outside the GPU's engines (DMA): copies of it are out of date.
    void Wrote(uint32_t addr, uint32_t size) { if (backend) backend->Written(addr, size); Invalidate(addr, size); }
    /// Guest memory, as the GPU reaches it.
    uint8_t* Memory(uint32_t paddr, uint32_t size) const { return host_(paddr, size); }
    const LightTables& light_tables() const { return light_tables_; }
    const float (&fog_table() const)[128][2] { return fog_table_; }

private:
    void Draw(bool indexed);
    void NoteMissing();  // the features this draw asks for that are not drawn, into stats.missing
    void LoadVertex(uint32_t index, float in[16][4]) const;
    bool Shade(float (*r)[4], Vertex* v) const;  // runs the shader over `r` (ShaderProgram::Run); false when it ran too long
    void Output(const float (*out)[4], Vertex* v) const;  // a vertex from the shader's outputs
    void Assemble(const Vertex& v);
    void Triangle(const Vertex& a, const Vertex& b, const Vertex& c);
    void Rasterize(const Vertex* v);
    using Texture = BoundTexture;
    /// A texel through the unit's filter and wrap modes at level of detail `lod` (TextureLod: above 0 minified, the
    /// mip levels and min filter); face >= 0: of that cube face; shadow_z >= 0: shadow texels tested against that
    /// depth (24 bits).
    static uint32_t Sample(const Texture& t, float s, float v, int face = -1, int64_t shadow_z = -1, float lod = 0);
    static uint32_t SampleLevel(const Texture& t, int level, bool linear, float s, float v, int face, int64_t shadow_z);
    void FixedAttribute(uint32_t word);
    void Write(uint32_t id, uint32_t value, uint32_t mask);

    /// Textures decoded once, kept while their bytes stay the same: compared again in each command list (the CPU
    /// and the other engines write memory only between lists) and after a draw wrote over them.
    struct Decoded { std::vector<uint8_t> raw; std::vector<uint32_t> texels; uint32_t paddr = 0; uint64_t checked = 0, id = 0; const Replacement* hd = nullptr; };
    std::unordered_map<uint64_t, Decoded> decoded_;
    struct Movie { uint32_t paddr = 0, format = 0; int w = 0, h = 0; };
    Movie movies_[4];  // the last pictures y2r:u wrote, one per address (games double-buffer)
    uint64_t generation_ = 1;
    struct Pool;
    bool skipping_ = false;  // the picture being drawn is skipped (skip_picture)
    std::vector<uint32_t> skipped_;  // where skipped pictures would have gone, until a screen swaps to them
    int refused_ = 0;  // swaps refused in a row (TakeSkipped)
    std::unique_ptr<Pool> pool_;  // made at the first big triangle
    ShaderProgram program_;  // vs, decoded
    std::vector<uint32_t> slot_of_;  // Draw: a vertex index's place among the draw's distinct ones, ~0 when none

    Host host_;
    LightTables light_tables_;
    float fog_table_[128][2] = {};  // each entry the fog's factor and the step to the next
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
