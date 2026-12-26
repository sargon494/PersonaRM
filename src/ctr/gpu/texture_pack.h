#pragma once

// HD texture packs in the layout 3DS players already use (docs/CTR_GPU.md, "Texture packs"): a folder per title,
// <dir>/<TITLEID>/, of PNGs named tex1_<w>x<h>_<hash>_<format>[_mip<n>].png, plus an optional pack.json. The hash
// is CityHash64 of the texture as stored in guest memory ("use_new_hash": true) or, for packs without pack.json or
// with it false, of the texture decoded to linear rows (the legacy hash). Matches Azahar's custom texture manager
// (src/video_core/custom_textures and rasterizer_cache, GPLv3 or later; THIRD_PARTY_NOTICES.md) so existing
// packs load unchanged. PNGs are read on a worker thread on first use (the original is drawn until then) and kept.

#include <cstddef>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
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

/// A cached GPU texture for `Evict`: its key, the flush that last drew with it, its size in bytes.
struct CacheUse { uint64_t key = 0, used = 0, bytes = 0; };
/// Least recently used first: the keys to drop so the rest fit in `budget` bytes. Those used at or after `keep_from`
/// stay even over the budget (the frame being drawn needs them).
std::vector<uint64_t> Evict(std::vector<CacheUse> items, uint64_t budget, uint64_t keep_from);

class TexturePack {
public:
    TexturePack() = default;
    TexturePack(const TexturePack&) = delete;
    TexturePack& operator=(const TexturePack&) = delete;
    ~TexturePack();

    /// Scans `dir` for the pack of `title_id`: <dir>/<TITLEID>/ when it exists, else `dir` itself. Returns the
    /// number of textures found (0 for no folder); `log` gets one line per problem.
    size_t Open(const std::string& dir, uint64_t title_id, std::string* log = nullptr);
    /// Writes each texture it is asked for to <dir>/<TITLEID>/ in pack form, with a pack.json if there is none.
    void DumpTo(const std::string& dir, uint64_t title_id);

    /// The replacement for a texture, or null (Pica::replace_texture). On first use its PNG is queued for the worker
    /// and the replacement returned not ready yet; it turns ready once read, and stays not ready if it cannot be.
    const Pica::Replacement* Find(uint32_t format, int w, int h, const uint8_t* data, const uint32_t* texels);
    /// Until the worker has read every PNG asked for so far (tests, frame dumps that must show the pack).
    void Wait();

    bool new_hash = true;  // pack.json "use_new_hash"; false (legacy) for a pack without pack.json
    bool flip = true;      // pack.json "flip_png_files": the PNG's top row is the texture's last row
    std::atomic<size_t> loaded{0}, failed{0};
    size_t dumped = 0;

private:
    struct Entry { std::string path; std::unique_ptr<Pica::Replacement> image; };
    void Work();
    std::unordered_map<uint64_t, Entry> entries_;
    std::mutex mutex_;
    std::condition_variable wake_, idle_;
    std::deque<Entry*> queue_;  // entries whose PNG is to be read; map nodes never move
    size_t busy_ = 0;
    bool stop_ = false;
    std::thread worker_;  // started at the first PNG asked for
    std::string dump_dir_;
    std::unordered_set<uint64_t> dumped_hashes_;
};

} // namespace personarm::ctr::gpu
