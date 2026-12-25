#pragma once

// HD texture packs in the layout 3DS players already use (docs/CTR_GPU.md, "Texture packs"): a folder per title,
// <dir>/<TITLEID>/, of PNGs named tex1_<w>x<h>_<hash>_<format>[_mip<n>].png, plus an optional pack.json. The hash
// is CityHash64 of the texture as stored in guest memory ("use_new_hash": true) or, for packs without pack.json or
// with it false, of the texture decoded to linear rows (the legacy hash). Matches Azahar's custom texture manager
// (src/video_core/custom_textures and rasterizer_cache, GPLv3 or later; THIRD_PARTY_NOTICES.md) so existing
// packs load unchanged. PNGs are read on first use and kept.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ctr/gpu/pica.h"

namespace personarm::ctr::gpu {

/// Google's CityHash64 (v1.1), the hash packs name textures by.
uint64_t CityHash64(const uint8_t* data, size_t size);

/// A texture's pack hash: `data` its bytes as stored (format, w x h, level 0), `texels` the same decoded as Pica
/// keeps them (0xAABBGGRR, row 0 first as sampled). New hash: of `data`. Legacy: of the linear rows, the stored
/// bytes of a pixel for formats RGBA8..RGBA4 and the decoded RGBA bytes for the others.
uint64_t TextureHash(uint32_t format, int w, int h, const uint8_t* data, const uint32_t* texels, bool new_hash);

/// "tex1_<w>x<h>_<HASH>_<format>_mip0.png", the name a pack's texture has.
std::string TextureFileName(int w, int h, uint64_t hash, uint32_t format);

class TexturePack {
public:
    /// Scans `dir` for the pack of `title_id`: <dir>/<TITLEID>/ when it exists, else `dir` itself. Returns the
    /// number of textures found (0 for no folder); `log` gets one line per problem.
    size_t Open(const std::string& dir, uint64_t title_id, std::string* log = nullptr);
    /// Writes each texture it is asked for to <dir>/<TITLEID>/ in pack form, with a pack.json if there is none.
    void DumpTo(const std::string& dir, uint64_t title_id);

    /// The replacement for a texture, loading its PNG on first use, or null (Pica::replace_texture).
    const Pica::Replacement* Find(uint32_t format, int w, int h, const uint8_t* data, const uint32_t* texels);

    bool new_hash = true;  // pack.json "use_new_hash"; false (legacy) for a pack without pack.json
    bool flip = true;      // pack.json "flip_png_files": the PNG's top row is the texture's last row
    size_t loaded = 0, dumped = 0;

private:
    struct Entry { std::string path; std::unique_ptr<Pica::Replacement> image; bool tried = false; };
    std::unordered_map<uint64_t, Entry> entries_;
    std::string dump_dir_;
    std::unordered_set<uint64_t> dumped_hashes_;
};

} // namespace personarm::ctr::gpu
