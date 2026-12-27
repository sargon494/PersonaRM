#pragma once
// The PICA200's pixel stage on the host GPU (SDL_gpu: D3D12 on Windows, Vulkan elsewhere), behind Pica::backend:
// docs/CTR_GPU.md, "Drawing on the host GPU". Pica keeps the command lists, the vertex shader, clipping and culling
// on the CPU and hands each triangle over; here it is drawn with one shader that reads the draw's state (texture
// units, combiners, fragment lighting, fog, alpha test) from a constant buffer, and pipelines for the fixed-function
// rest (blending, write mask, depth test). Color and depth buffers live on the GPU at the internal resolution
// (surfaces, keyed by the guest memory they stand for); memory gets their bytes back only when the CPU side reads
// them (Pica::SyncMemory), and display transfers to the screens stay on the GPU. Needs SDL3.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "ctr/gpu/pica.h"

#include <SDL3/SDL_gpu.h>

struct SDL_Renderer;
struct SDL_Texture;

namespace personarm::ctr::gpu {

/// The pixel stage's state as the shader reads it (kShaderPs, cbuffer State: the same layout, 16-byte rows).
struct FragState {
    uint32_t tev[6][4] = {};     // per stage: sources, operands, combiners, scales
    uint32_t konst[8] = {};      // per stage: its constant color
    uint32_t misc[4] = {};       // 0x0E0 (buffer updates, fog), 0x0FD buffer color, 0x104 alpha test, 0x080 texture config
    uint32_t tex[3][4] = {};     // per unit: parameters, border color, width, height (0 when nothing is bound)
    uint32_t texl[3][4] = {};    // per unit: LOD register, mip levels, log2 of texels a pixel over the internal one's (float), HD pack's own mips
    float depth[4] = {};         // scale, offset, 1 for a w-buffer, the depth buffer's largest value (0: none)
    uint32_t extra[4] = {};      // fog color, unit 0 shadow texture register, fragment lighting read, output rounded down to (Color, +1)
    float fog[128][2] = {};      // the fog table: factor, step to the next
    uint32_t light_config[4] = {};  // configuration, lights, bump (mode | unit << 4 | rebuild << 8), shadow bits
    uint32_t lookup[8][4] = {};  // d0, d1, fresnel, reflect red, green, blue, spotlight: on, input, absolute; [7] fresnel/clamp bits
    float lookup_scale[8] = {};
    float ambient[4] = {};
    float light[8][8][4] = {};   // per light: specular0, specular1, diffuse, ambient, position, direction, spot, (bias, scale, flags, number)
};
static_assert(sizeof(FragState) % 16 == 0, "constant buffer rows");

/// Whether the combiners read the fragment lighting colors (sources 1 and 2); else lighting is not worked out, as in
/// the software rasterizer.
bool CombinersReadLighting(const uint32_t* regs);
/// The draw's state from the registers, the fog table, the bound textures and, when `lit`, the lighting.
void ReadFragState(const uint32_t* regs, const float fog[128][2], const BoundTexture tex[3], const Lighting* lit, FragState* s, uint32_t scale = 1);
/// What a pipeline bakes in: blending, color write mask, depth test and write, and whether a depth buffer is attached
/// (`alpha`: the color buffer has an alpha channel; else alpha is not written, it reads as 255).
uint64_t PipelineKey(const uint32_t* regs, bool depth, bool alpha);
/// FNV-1a over bytes (state deduplication).
uint64_t HashBytes(const void* p, size_t n);

/// A GPU copy of a guest buffer.
struct Surface {
    enum Kind : uint8_t { kColor, kDepth, kLinear };  // a tiled color buffer, a tiled depth buffer, a linear picture (a screen's)
    uint32_t addr = 0, w = 0, h = 0, format = 0;      // format: Color for kColor and kLinear, 0-3 (D16, -, D24, D24S8) for kDepth
    Kind kind = kColor;
    bool gpu_newer = false;     // drawn since memory last got its bytes
    bool stale = false;         // memory or another shape of these bytes holds newer ones: copied again before the next use
    uint32_t synced_from = 0, synced_to = 0;  // while gpu_newer, bytes (from addr) memory holds as the GPU does: a band Fill did
    uint64_t used = 0;
    uint64_t version = 0;       // counts writes, for `sampled`
    SDL_GPUTexture* tex = nullptr;
    SDL_GPUTexture* sampled = nullptr;  // sampled as a texture: upright (as Pica decodes), at sampled_w x sampled_h
    uint32_t sampled_w = 0, sampled_h = 0;
    uint64_t sampled_version = ~0ull;
    SDL_GPUTextureFormat host = SDL_GPU_TEXTUREFORMAT_INVALID;  // tex's format: the guest's bits where the GPU has them
    uint32_t BytesPerPixel() const;
    uint32_t Bytes() const { return w * h * BytesPerPixel(); }
    bool Overlaps(uint32_t a, uint32_t n) const { return addr < a + n && a < addr + Bytes(); }
    bool Same(uint32_t a, uint32_t ww, uint32_t hh, uint32_t f, Kind k) const { return addr == a && w == ww && h == hh && format == f && kind == k; }
};

class PicaGpu final : public Backend {
public:
    ~PicaGpu() override;
    /// On `device` when it takes this platform's shaders (a window's SDL GPU renderer), else on a device of its own.
    /// scale: the internal resolution, 1-8 times the console's. False + err: nothing made, draw in software.
    bool Init(uint32_t scale, std::string* err, SDL_GPUDevice* device = nullptr);
    void Shutdown();
    /// Draws `p`'s triangles from now on (sets p->backend); null detaches.
    void Attach(Pica* p);
    uint32_t Scale() const { return scale_; }
    const char* Driver() const;

    void Triangle(Pica& p, const Vertex* v, const float win[3][4]) override;
    bool Sync(uint32_t addr, uint32_t size) override;
    void Written(uint32_t addr, uint32_t size) override;
    void Fill(Pica& p, uint32_t start, uint32_t end, uint32_t value, uint32_t control) override;
    bool Transfer(Pica& p, uint32_t in, uint32_t out, uint32_t in_size, uint32_t out_size, uint32_t flags) override;
    bool Copy(Pica& p, uint32_t in, uint32_t out, uint32_t size, uint32_t in_gap, uint32_t out_gap) override;
    bool DrawnTexture(uint32_t addr, uint32_t format, BoundTexture* t) override;

    /// What a screen shows from the framebuffer at `addr` (stored a column at a time, `stride` bytes each, `columns`
    /// of them, 240 pixels high), upright at the internal resolution, as a texture of `r` (an SDL GPU renderer on this
    /// device). Null when the GPU does not hold that picture: memory does (Runtime::Screen).
    SDL_Texture* ScreenTexture(int screen, uint32_t addr, Color format, uint32_t stride, uint32_t columns, SDL_Renderer* r);
    /// Submits the work recorded so far; `wait`: and waits for it.
    void Flush(bool wait = false);

    struct Counters { uint64_t flushes = 0, readbacks = 0, uploads = 0, textures = 0, pipelines = 0, draws = 0; };
    Counters counters;
    /// Bytes of decoded textures kept on the GPU before the least recently drawn go (HD packs are the big ones).
    uint64_t texture_budget = 1ull << 30;
    /// How a movie picture (y2r:u's, BoundTexture::movie_w) is enlarged to the internal resolution: 0 as the game
    /// samples it (square pixels), 1 bilinear, 2 Catmull-Rom (smooth with crisp edges). Drawing only.
    int movie_filter = 2;

private:
    struct GpuVertex { float pos[4], color[4], uv01[4], uv2[4], quat[4], view[4]; };  // uv2: set 2, set 0's w, 1/w; view.w: z/w
    struct BlitParams { float ax[4], ay[4], org[4]; uint32_t n[4]; };  // source texel = ax * x + ay * y + org, n.x by n.y averaged
    struct Op {
        enum Kind : uint8_t { kDraw, kUpload, kDownload, kBlit, kClear, kMips } kind = kDraw;  // kMips: dst's levels from level 0
        SDL_GPUTexture* dst = nullptr;    // draw, blit, clear: the color target (null: depth only); upload: the texture
        SDL_GPUTexture* depth = nullptr;  // draw: its depth buffer; blit, clear: the depth target
        SDL_GPUTexture* src = nullptr;    // blit, download: the source
        uint32_t first = 0, count = 0;    // draw: vertices; upload, download: staging offset, row pitch (texels)
        uint32_t w = 0, h = 0;            // the target's size (upload, download: the region's)
        uint64_t pipe = 0, batch = 0;     // draw: PipelineKey with the target's format in bits 42-49; blit: the target's format
        uint32_t state = 0;               // draw: its FragState; upload: the mip level
        SDL_GPUTexture* tex[4] = {};
        int32_t scissor[4] = {};
        float color[4] = {};              // draw: blend constant; clear: color, or depth in [0]
        BlitParams blit{};
    };
    struct Cached { SDL_GPUTexture* tex = nullptr; uint64_t used = 0; uint32_t w = 0, h = 0; uint64_t bytes = 0; };

    Surface* GetSurface(uint32_t addr, uint32_t w, uint32_t h, uint32_t format, Surface::Kind kind, bool fresh);
    void Overwrite(Surface* s);
    void Remove(Surface* s);
    void Upload(Surface* s);
    void Readback(Surface* s);
    void NewState(Pica& p);
    SDL_GPUTexture* Texture(const BoundTexture& t);
    SDL_GPUTexture* LutTexture(const LightTables& t);
    SDL_GPUTexture* Temp(uint32_t w, uint32_t h, bool depth);
    uint32_t Stage(const void* rows, uint32_t row_bytes, uint32_t h, uint32_t pitch_bytes);
    SDL_GPUGraphicsPipeline* Pipeline(uint64_t key);
    SDL_GPUGraphicsPipeline* BlitPipeline(SDL_GPUTextureFormat f);
    SDL_GPUTextureFormat HostFormat(Surface::Kind kind, uint32_t format) const;
    void Blit(SDL_GPUTexture* src, SDL_GPUTexture* dst, uint32_t dw, uint32_t dh, const BlitParams& b, bool depth,
              SDL_GPUTextureFormat f = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);

    Pica* pica_ = nullptr;
    SDL_GPUDevice* dev_ = nullptr;
    bool own_ = false;
    uint32_t scale_ = 1;
    SDL_GPUShader *vs_ = nullptr, *ps_ = nullptr, *blit_vs_ = nullptr, *blit_ps_ = nullptr, *blit_depth_ps_ = nullptr;
    std::unordered_map<uint64_t, SDL_GPUGraphicsPipeline*> pipes_;
    SDL_GPUGraphicsPipeline* blit_depth_pipe_ = nullptr;
    bool small_targets_[5] = {};  // per Color: the GPU draws to a texture of its bits (RGB565, RGB5A1, RGBA4)
    SDL_GPUSampler* sampler_ = nullptr;
    SDL_GPUTexture* dummy_ = nullptr;
    std::vector<std::unique_ptr<Surface>> surfaces_;
    std::unordered_map<uint64_t, Cached> textures_;  // by BoundTexture::id
    uint64_t texture_bytes_ = 0;  // of textures_
    std::unordered_map<uint64_t, Cached> temps_;     // by size and kind
    struct Lut { uint64_t version = 0; Cached c; };
    std::vector<Lut> luts_;
    SDL_GPUTexture* present_[2] = {};
    SDL_Texture* present_sdl_[2] = {};
    uint32_t present_w_[2] = {};
    SDL_Renderer* present_ren_ = nullptr;

    // recorded since the last Flush
    std::vector<GpuVertex> verts_;
    std::vector<uint8_t> staging_;
    std::vector<FragState> states_;
    std::vector<Op> ops_;
    uint32_t down_bytes_ = 0;
    uint64_t flush_id_ = 1, batches_ = 0;
    // the draw being recorded
    bool cur_valid_ = false;
    Op cur_{};
    uint64_t cur_hash_ = 0;
    Surface *cur_color_ = nullptr, *cur_depth_ = nullptr;
    bool cur_flip_ = false;  // the buffer's orientation bit
    bool lit_ = false;

    SDL_GPUBuffer* vbuf_ = nullptr;
    SDL_GPUTransferBuffer *up_ = nullptr, *down_ = nullptr;
    uint32_t vbuf_size_ = 0, up_size_ = 0, down_size_ = 0;
    SDL_GPUFence* fence_ = nullptr;
};

} // namespace personarm::ctr::gpu
