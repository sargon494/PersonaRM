// HD texture packs: texture_pack.h. File names, pack.json and both hashes follow Azahar's custom texture manager
// (Copyright 2023-2026 Citra Emulator Project / Azahar Emulator Project, GPLv3 or later; THIRD_PARTY_NOTICES.md).

#include "ctr/gpu/texture_pack.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>

#include "core/json_lite.h"
#include "loader/png_codec.h"

namespace fs = std::filesystem;

namespace personarm::ctr::gpu {

namespace {

// CityHash64 from Google's CityHash v1.1, as Azahar's common/cityhash.cpp has it:
// Copyright (c) 2011 Google, Inc. (MIT License; full text in THIRD_PARTY_NOTICES.md). CityHash, by Geoff Pike and
// Jyrki Alakuijala. Little-endian loads.
using u64 = uint64_t;
constexpr u64 k0 = 0xc3a5c85c97cb3127ULL, k1 = 0xb492b66fbe98f273ULL, k2 = 0x9ae16a3b2f90404fULL;
u64 Fetch64(const uint8_t* p) { u64 v; std::memcpy(&v, p, 8); return v; }
u64 Fetch32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
u64 Rotate(u64 v, int s) { return s == 0 ? v : (v >> s) | (v << (64 - s)); }
u64 ShiftMix(u64 v) { return v ^ (v >> 47); }
u64 Swap64(u64 v) {
    u64 r = 0;
    for (int i = 0; i < 8; ++i) r = r << 8 | (v >> (8 * i) & 0xFF);
    return r;
}
u64 HashLen16(u64 u, u64 v, u64 mul = 0x9ddfea08eb382d69ULL) {  // the default is Hash128to64
    u64 a = (u ^ v) * mul;
    a ^= a >> 47;
    u64 b = (v ^ a) * mul;
    b ^= b >> 47;
    return b * mul;
}
u64 HashLen0to16(const uint8_t* s, size_t len) {
    if (len >= 8) {
        const u64 mul = k2 + len * 2, a = Fetch64(s) + k2, b = Fetch64(s + len - 8);
        const u64 c = Rotate(b, 37) * mul + a, d = (Rotate(a, 25) + b) * mul;
        return HashLen16(c, d, mul);
    }
    if (len >= 4) {
        const u64 mul = k2 + len * 2, a = Fetch32(s);
        return HashLen16(len + (a << 3), Fetch32(s + len - 4), mul);
    }
    if (len > 0) {
        const uint32_t y = uint32_t(s[0]) + (uint32_t(s[len >> 1]) << 8), z = uint32_t(len) + (uint32_t(s[len - 1]) << 2);
        return ShiftMix(y * k2 ^ z * k0) * k2;
    }
    return k2;
}
u64 HashLen17to32(const uint8_t* s, size_t len) {
    const u64 mul = k2 + len * 2, a = Fetch64(s) * k1, b = Fetch64(s + 8), c = Fetch64(s + len - 8) * mul, d = Fetch64(s + len - 16) * k2;
    return HashLen16(Rotate(a + b, 43) + Rotate(c, 30) + d, a + Rotate(b + k2, 18) + c, mul);
}
std::pair<u64, u64> WeakHashLen32WithSeeds(u64 w, u64 x, u64 y, u64 z, u64 a, u64 b) {
    a += w;
    b = Rotate(b + a + z, 21);
    const u64 c = a;
    a += x;
    a += y;
    b += Rotate(a, 44);
    return {a + z, b + c};
}
std::pair<u64, u64> WeakHashLen32WithSeeds(const uint8_t* s, u64 a, u64 b) {
    return WeakHashLen32WithSeeds(Fetch64(s), Fetch64(s + 8), Fetch64(s + 16), Fetch64(s + 24), a, b);
}
u64 HashLen33to64(const uint8_t* s, size_t len) {
    const u64 mul = k2 + len * 2;
    u64 a = Fetch64(s) * k2;
    u64 b = Fetch64(s + 8);
    const u64 c = Fetch64(s + len - 24), d = Fetch64(s + len - 32), e = Fetch64(s + 16) * k2, f = Fetch64(s + 24) * 9;
    const u64 g = Fetch64(s + len - 8), h = Fetch64(s + len - 16) * mul;
    const u64 u = Rotate(a + g, 43) + (Rotate(b, 30) + c) * 9, v = ((a + g) ^ d) + f + 1;
    const u64 w = Swap64((u + v) * mul) + h, x = Rotate(e + f, 42) + c, y = (Swap64((v + w) * mul) + g) * mul;
    const u64 z = e + f + c;
    a = Swap64((x + z) * mul + y) + b;
    b = ShiftMix((z + a) * mul + d + h) * mul;
    return b + x;
}

void Log(std::string* log, const std::string& line) { if (log) *log += line + "\n"; }

} // namespace

uint64_t CityHash64(const uint8_t* s, size_t len) {
    if (len <= 16) return HashLen0to16(s, len);
    if (len <= 32) return HashLen17to32(s, len);
    if (len <= 64) return HashLen33to64(s, len);
    u64 x = Fetch64(s + len - 40);
    u64 y = Fetch64(s + len - 16) + Fetch64(s + len - 56);
    u64 z = HashLen16(Fetch64(s + len - 48) + len, Fetch64(s + len - 24));
    std::pair<u64, u64> v = WeakHashLen32WithSeeds(s + len - 64, len, z);
    std::pair<u64, u64> w = WeakHashLen32WithSeeds(s + len - 32, y + k1, x);
    x = x * k1 + Fetch64(s);
    len = (len - 1) & ~size_t(63);
    do {
        x = Rotate(x + y + v.first + Fetch64(s + 8), 37) * k1;
        y = Rotate(y + v.second + Fetch64(s + 48), 42) * k1;
        x ^= w.second;
        y += v.first + Fetch64(s + 40);
        z = Rotate(z + w.first, 33) * k1;
        v = WeakHashLen32WithSeeds(s, v.second * k1, x + w.first);
        w = WeakHashLen32WithSeeds(s + 32, z + w.second, y + Fetch64(s + 16));
        std::swap(z, x);
        s += 64;
        len -= 64;
    } while (len != 0);
    return HashLen16(HashLen16(v.first, w.first) + ShiftMix(y) * k1 + z, HashLen16(v.second, w.second) + x);
}

uint64_t TextureHash(uint32_t format, int w, int h, const uint8_t* data, const uint32_t* texels, bool new_hash) {
    const size_t n = size_t(w) * size_t(h);
    if (new_hash) return CityHash64(data, n * size_t(TexelBits(format)) / 8);
    if (format > RGBA4) return CityHash64(reinterpret_cast<const uint8_t*>(texels), n * 4);  // decoded to RGBA
    // the color formats keep their own bytes, a pixel's bytes as stored, in the rows Pica samples
    const uint32_t bpp = uint32_t(TexelBits(format)) / 8;
    std::vector<uint8_t> linear(n * bpp);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            std::memcpy(&linear[(size_t(y) * size_t(w) + size_t(x)) * bpp], data + TiledOffset(uint32_t(x), uint32_t(h - 1 - y), uint32_t(w), bpp), bpp);
    return CityHash64(linear.data(), linear.size());
}

std::string TextureFileName(int w, int h, uint64_t hash, uint32_t format) {
    char name[80];
    std::snprintf(name, sizeof name, "tex1_%dx%d_%016llX_%u_mip0.png", w, h, static_cast<unsigned long long>(hash), format);
    return name;
}

static std::string TitleFolder(uint64_t title_id) {
    char id[24];
    std::snprintf(id, sizeof id, "%016llX", static_cast<unsigned long long>(title_id));
    return id;
}

size_t TexturePack::Open(const std::string& dir, uint64_t title_id, std::string* log) {
    std::error_code ec;
    fs::path root = fs::u8path(dir);
    if (fs::is_directory(root / TitleFolder(title_id), ec)) root /= TitleFolder(title_id);
    if (!fs::is_directory(root, ec)) return 0;

    // pack.json: the options, and textures named by other files ("textures": {"<hash>": "file" or ["file", ...]})
    std::unordered_map<std::string, std::vector<uint64_t>> mapped;
    new_hash = false;  // no pack.json: a pack made before it existed
    std::ifstream in(root / "pack.json", std::ios::binary);
    if (in.is_open()) {
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::string err;
        const auto json = JsonValue::Parse(text, &err);
        const JsonValue* options = json ? json->Find("options") : nullptr;
        if (!options || !options->IsObject()) Log(log, "pack.json: no options (" + err + "), using the defaults");
        else {
            new_hash = options->BoolOr("use_new_hash", false);
            flip = options->BoolOr("flip_png_files", true);
        }
        if (const JsonValue* textures = json ? json->Find("textures") : nullptr)
            for (const auto& [key, value] : textures->Members()) {
                char* end = nullptr;
                const uint64_t hash = std::strtoull(key.c_str(), &end, 16);
                if (end == key.c_str()) { Log(log, "pack.json: bad hash " + key); continue; }
                auto add = [&](const JsonValue& f) { if (f.IsString()) mapped[fs::u8path(f.AsString()).filename().u8string()].push_back(hash); };
                if (value.IsArray()) for (const JsonValue& f : value.Items()) add(f);
                else add(value);
            }
    }

    size_t found = 0;
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const std::string name = it->path().filename().u8string();
        // <name>[.<map>].png; a map other than the color one (".norm") is not drawn here
        std::vector<std::string> parts;
        for (size_t at = 0, dot; ; at = dot + 1) {
            dot = name.find('.', at);
            parts.push_back(name.substr(at, dot == std::string::npos ? dot : dot - at));
            if (dot == std::string::npos) break;
        }
        if (parts.size() > 3 || parts.size() < 2 || parts.back() != "png") continue;
        if (parts.size() == 3 && parts[1] == "norm") continue;
        std::vector<uint64_t> hashes;
        if (auto m = mapped.find(name); m != mapped.end()) hashes = m->second;
        unsigned w = 0, h = 0, format = 0;
        unsigned long long hash = 0;
        if (std::sscanf(parts[0].c_str(), "tex1_%ux%u_%llX_%u", &w, &h, &hash, &format) == 4) hashes.push_back(hash);
        for (const uint64_t k : hashes)
            if (entries_.emplace(k, Entry{it->path().u8string(), nullptr}).second) ++found;
    }
    return found;
}

void TexturePack::DumpTo(const std::string& dir, uint64_t title_id) {
    const fs::path root = fs::u8path(dir) / TitleFolder(title_id);
    std::error_code ec;
    fs::create_directories(root, ec);
    dump_dir_ = root.u8string();
    if (fs::exists(root / "pack.json", ec)) return;
    std::ofstream out(root / "pack.json", std::ios::binary);
    out << "{\n    \"author\": \"\",\n    \"version\": \"1.0.0\",\n    \"description\": \"\",\n    \"options\": {\n"
           "        \"skip_mipmap\": false,\n        \"flip_png_files\": true,\n        \"use_new_hash\": "
        << (new_hash ? "true" : "false") << "\n    }\n}\n";
}

const Pica::Replacement* TexturePack::Find(uint32_t format, int w, int h, const uint8_t* data, const uint32_t* texels) {
    if (entries_.empty() && dump_dir_.empty()) return nullptr;
    const uint64_t hash = TextureHash(format, w, h, data, texels, new_hash);
    if (!dump_dir_.empty() && dumped_hashes_.insert(hash).second) {
        const fs::path file = fs::u8path(dump_dir_) / TextureFileName(w, h, hash, format);
        std::error_code ec;
        if (!fs::exists(file, ec)) {
            std::vector<uint32_t> png(size_t(w) * size_t(h));
            for (int y = 0; y < h; ++y)  // a PNG's top row is the texture's last
                std::memcpy(&png[size_t(y) * size_t(w)], texels + size_t(h - 1 - y) * size_t(w), size_t(w) * 4);
            if (PngCodec::EncodeToFile(file.u8string(), uint32_t(w), uint32_t(h), reinterpret_cast<const uint8_t*>(png.data()))) ++dumped;
        }
    }
    const auto it = entries_.find(hash);
    if (it == entries_.end()) return nullptr;
    Entry& e = it->second;
    if (!e.image) {  // first use: read on the worker, so the game never waits for a PNG
        e.image = std::make_unique<Pica::Replacement>();
        e.image->ready.store(false);
        std::lock_guard<std::mutex> lock(mutex_);
        queue_.push_back(&e);
        if (!worker_.joinable()) worker_ = std::thread([this] { Work(); });
        wake_.notify_one();
    }
    return e.image.get();
}

void TexturePack::Work() {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        wake_.wait(lock, [this] { return stop_ || !queue_.empty(); });
        if (stop_) return;
        Entry* e = queue_.front();
        queue_.pop_front();
        ++busy_;
        lock.unlock();
        // shortcut: kept for the whole run (no CPU-side budget); drop images not drawn for a while if packs get huge
        std::string err;
        Pica::Replacement& r = *e->image;
        if (auto png = PngCodec::DecodeFile(e->path, &err); png && png->width && png->height) {
            r.w = int(png->width);
            r.h = int(png->height);
            r.texels.resize(size_t(r.w) * size_t(r.h));
            for (int y = 0; y < r.h; ++y)
                std::memcpy(&r.texels[size_t(y) * size_t(r.w)], &png->rgba[size_t(flip ? r.h - 1 - y : y) * size_t(r.w) * 4], size_t(r.w) * 4);
            r.ready.store(true, std::memory_order_release);  // Pica's Bind reads texels, w and h after seeing this
            ++loaded;
        } else {
            std::fprintf(stderr, "texture pack: cannot read %s: %s\n", e->path.c_str(), err.c_str());
            ++failed;
        }
        lock.lock();
        --busy_;
        if (queue_.empty() && !busy_) idle_.notify_all();
    }
}

void TexturePack::Wait() {
    std::unique_lock<std::mutex> lock(mutex_);
    idle_.wait(lock, [this] { return queue_.empty() && !busy_; });
}

TexturePack::~TexturePack() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (worker_.joinable()) worker_.join();
}

std::vector<uint64_t> Evict(std::vector<CacheUse> items, uint64_t budget, uint64_t keep_from) {
    uint64_t total = 0;
    for (const CacheUse& c : items) total += c.bytes;
    std::sort(items.begin(), items.end(), [](const CacheUse& a, const CacheUse& b) { return a.used < b.used; });
    std::vector<uint64_t> out;
    for (const CacheUse& c : items) {
        if (total <= budget || c.used >= keep_from) break;
        out.push_back(c.key);
        total -= c.bytes;
    }
    return out;
}

} // namespace personarm::ctr::gpu
