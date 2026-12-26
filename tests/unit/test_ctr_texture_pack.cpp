// Tests for src/ctr/gpu/texture_pack: CityHash64 against values from the reference implementation, both pack hashes,
// pack folders (names, pack.json, flipped rows), PNGs read on the worker (not ready until then, never for a bad
// file), the GPU cache's LRU over a byte budget, and a draw that samples a larger replacement once it is ready,
// dropped again when the texture's bytes change. Synthetic textures only, no game data.
#undef NDEBUG
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

#include "ctr/gpu/pica.h"
#include "ctr/gpu/texture_pack.h"
#include "loader/png_codec.h"

using namespace personarm::ctr::gpu;
namespace fs = std::filesystem;

static int g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

static void TestCityHash() {
    // Azahar's common/cityhash.cpp on bytes i * 7 + 3, lengths covering every branch
    static const struct { size_t len; uint64_t hash; } kRef[] = {
        {0, 0x9AE16A3B2F90404Full}, {1, 0xBEC09CC447469D8Bull}, {3, 0x40B4412E33EEFD64ull}, {4, 0xF3C7EE05197A7B92ull},
        {7, 0x4FEF0B39C12AA9A4ull}, {8, 0x0C97ECBC1E9D2626ull}, {15, 0x2CA35F0A039B4F1Bull}, {16, 0x7EDA0ED8C837A168ull},
        {17, 0xC9518FE63EBF6127ull}, {31, 0xBD5CA6EE28FC43CBull}, {32, 0xA53F806F23A314E8ull}, {33, 0x0D861240F8A6C64Bull},
        {63, 0x4195AF3F87CE359Cull}, {64, 0x1CCEFEA99389AE75ull}, {65, 0xACF6A69F1F078342ull}, {100, 0x90D13909657DCF12ull},
        {128, 0x899E1A09ACBBA491ull}, {1000, 0x94A5DB893804C92Eull}, {4096, 0x8FC9C0FA8DB60258ull},
    };
    std::vector<uint8_t> b(4096);
    for (size_t i = 0; i < b.size(); ++i) b[i] = uint8_t(i * 7 + 3);
    for (const auto& r : kRef) CHECK(CityHash64(b.data(), r.len) == r.hash);
}

static void TestHashes() {
    // an 8x8 RGB565 texture: the new hash covers its 128 stored bytes; the legacy one its pixels' bytes in linear rows,
    // row 0 the last stored row
    std::vector<uint8_t> t(128);
    for (size_t i = 0; i < t.size(); ++i) t[i] = uint8_t(i * 13 + 1);
    std::vector<uint32_t> texels(64);
    for (uint32_t y = 0; y < 8; ++y)
        for (uint32_t x = 0; x < 8; ++x) texels[y * 8 + x] = DecodeTexel(RGB565, t.data(), 8, x, 7 - y);
    CHECK(TextureHash(RGB565, 8, 8, t.data(), texels.data(), true) == CityHash64(t.data(), 128));
    std::vector<uint8_t> linear;
    for (uint32_t y = 0; y < 8; ++y)
        for (uint32_t x = 0; x < 8; ++x) {
            const uint8_t* p = &t[TiledOffset(x, 7 - y, 8, 2)];
            linear.insert(linear.end(), p, p + 2);
        }
    CHECK(TextureHash(RGB565, 8, 8, t.data(), texels.data(), false) == CityHash64(linear.data(), 128));
    // I8 and the other texture formats: the decoded RGBA bytes
    CHECK(TextureHash(I8, 8, 8, t.data(), texels.data(), false) == CityHash64(reinterpret_cast<const uint8_t*>(texels.data()), 256));
    CHECK(TextureHash(I8, 8, 8, t.data(), texels.data(), true) == CityHash64(t.data(), 64));
    CHECK(TextureFileName(64, 32, 0x00AB0000000000CDull, 12) == "tex1_64x32_00AB0000000000CD_12_mip0.png");
}

static fs::path NewDir(const char* name) {
    const fs::path dir = fs::temp_directory_path() / (std::string(name) + std::to_string(std::rand()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

static void Png(const fs::path& file, int w, int h, uint32_t (*rgba)(int x, int y)) {
    std::vector<uint32_t> px(size_t(w) * size_t(h));
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) px[size_t(y) * size_t(w) + size_t(x)] = rgba(x, y);
    CHECK(personarm::PngCodec::EncodeToFile(file.u8string(), uint32_t(w), uint32_t(h), reinterpret_cast<const uint8_t*>(px.data())));
}

static void TestPackFolder() {
    constexpr uint64_t kTitle = 0x00040000000E5C00ull;
    const fs::path root = NewDir("prm_texpack_");
    const fs::path dir = root / "00040000000E5C00";
    fs::create_directories(dir / "sub");
    std::vector<uint8_t> t(64, 0x42);  // 8x8 I8
    std::vector<uint32_t> texels(64, 0xFF424242);
    const uint64_t legacy = TextureHash(I8, 8, 8, t.data(), texels.data(), false);
    // no pack.json: the legacy hash; the top PNG row is the last texture row; files in subfolders count
    Png(dir / "sub" / TextureFileName(8, 8, legacy, I8), 16, 4, [](int, int y) { return y == 0 ? 0xFF0000FFu : 0xFF000000u; });
    Png(dir / ("tex1_8x8_" + std::string("0000000000000001") + "_7_mip0.norm.png"), 4, 4, [](int, int) { return 0u; });  // a normal map
    TexturePack pack;
    CHECK(pack.Open(root.u8string(), kTitle) == 1 && !pack.new_hash);
    const Pica::Replacement* r = pack.Find(I8, 8, 8, t.data(), texels.data());
    CHECK(r);
    pack.Wait();
    CHECK(r->ready && r->w == 16 && r->h == 4 && r->texels[3 * 16] == 0xFF0000FF && r->texels[0] == 0xFF000000 && pack.loaded == 1);
    CHECK(pack.Find(I8, 8, 8, t.data(), texels.data()) == r && pack.loaded == 1);  // loaded once
    texels[5] = 0xFF000000;  // the legacy hash reads the decoded texels
    CHECK(!pack.Find(I8, 8, 8, t.data(), texels.data()));

    // pack.json: the new hash, rows as stored, and a texture named by another file
    texels.assign(64, 0xFF424242);
    const uint64_t fresh = TextureHash(I8, 8, 8, t.data(), texels.data(), true);
    char json[256];
    std::snprintf(json, sizeof json, "{\"options\": {\"use_new_hash\": true, \"flip_png_files\": false}, \"textures\": {\"%016llX\": [\"stone.png\"]}}",
                  static_cast<unsigned long long>(fresh));
    std::ofstream(dir / "pack.json") << json;
    Png(dir / "stone.png", 2, 2, [](int, int y) { return y == 0 ? 0xFF00FF00u : 0xFF000000u; });
    TexturePack mapped;
    mapped.Open((root / "00040000000E5C00").u8string(), kTitle);  // the title's own folder works too
    CHECK(mapped.new_hash && !mapped.flip);
    r = mapped.Find(I8, 8, 8, t.data(), texels.data());
    mapped.Wait();
    CHECK(r && r->ready && r->w == 2 && r->texels[0] == 0xFF00FF00 && r->texels[2] == 0xFF000000);

    // dumping: pack-form names and a pack.json that loads them back
    const fs::path out = NewDir("prm_texdump_");
    TexturePack dump;
    dump.DumpTo(out.u8string(), kTitle);
    dump.Find(I8, 8, 8, t.data(), texels.data());
    dump.Find(I8, 8, 8, t.data(), texels.data());
    CHECK(dump.dumped == 1 && fs::exists(out / "00040000000E5C00" / TextureFileName(8, 8, fresh, I8)));
    TexturePack back;
    CHECK(back.Open(out.u8string(), kTitle) == 1 && back.new_hash && back.Find(I8, 8, 8, t.data(), texels.data()));
    back.Wait();
    CHECK(back.Find(I8, 8, 8, t.data(), texels.data())->texels[0] == 0xFF424242);
    fs::remove_all(root);
    fs::remove_all(out);
}

// The worker: many PNGs asked for at once all turn ready, each once; a file that is not a PNG stays not ready
// (the original is drawn) and is not asked for again; the pack goes away with work still queued.
static void TestAsync() {
    constexpr uint64_t kTitle = 0x00040000000E5C00ull;
    const fs::path root = NewDir("prm_texasync_");
    std::vector<std::vector<uint8_t>> tex;
    for (int i = 0; i < 40; ++i) {
        tex.emplace_back(64, uint8_t(i));
        Png(root / TextureFileName(8, 8, CityHash64(tex.back().data(), 64), I8), 32, 32, [](int x, int) { return 0xFF000000u | uint32_t(x); });
    }
    std::ofstream(root / "pack.json") << "{\"options\": {\"use_new_hash\": true}}";
    const std::vector<uint8_t> bad(64, 0xEE);
    std::ofstream(root / TextureFileName(8, 8, CityHash64(bad.data(), 64), I8), std::ios::binary) << "not a png";
    const std::vector<uint32_t> texels(64);
    {
        TexturePack pack;
        CHECK(pack.Open(root.u8string(), kTitle) == 41);
        std::vector<const Pica::Replacement*> got;
        for (const auto& t : tex) got.push_back(pack.Find(I8, 8, 8, t.data(), texels.data()));
        const Pica::Replacement* broken = pack.Find(I8, 8, 8, bad.data(), texels.data());
        pack.Wait();
        for (size_t i = 0; i < got.size(); ++i) CHECK(got[i] && got[i]->ready && got[i]->w == 32 && got[i]->texels[5] == 0xFF000005u);
        CHECK(broken && !broken->ready && pack.loaded == 40 && pack.failed == 1);
        CHECK(pack.Find(I8, 8, 8, bad.data(), texels.data()) == broken && pack.failed == 1);  // not read again
    }
    {
        TexturePack pack;  // destroyed with PNGs still queued: the worker stops, nothing waits
        pack.Open(root.u8string(), kTitle);
        for (const auto& t : tex) pack.Find(I8, 8, 8, t.data(), texels.data());
    }
    fs::remove_all(root);
}

// PicaGpu's texture cache over its byte budget: the least recently drawn go first, never those of the last flush.
static void TestEvict() {
    const std::vector<CacheUse> uses = {{1, 5, 100}, {2, 9, 100}, {3, 2, 100}, {4, 7, 100}};
    CHECK(Evict(uses, 400, 9).empty());                             // fits
    CHECK((Evict(uses, 250, 9) == std::vector<uint64_t>{3, 1}));      // the two oldest
    CHECK((Evict(uses, 0, 7) == std::vector<uint64_t>{3, 1}));        // 4 and 2 were drawn in the frame kept
    CHECK((Evict({{8, 1, 5000}, {9, 3, 10}}, 100, 4) == std::vector<uint64_t>{8}));  // one big one is enough
}

// guest memory for the draw
constexpr uint32_t kBase = 0x20000000;
static std::vector<uint8_t> g_mem(0x10000);
static uint8_t* HostOf(uint32_t pa, uint32_t size) {
    return pa >= kBase && pa - kBase + uint64_t(size) <= g_mem.size() ? &g_mem[pa - kBase] : nullptr;
}
static uint32_t ToF24(float f) {
    uint32_t b;
    std::memcpy(&b, &f, 4);
    const uint32_t sign = b >> 31, e = b >> 23 & 0xFF;
    return e == 0 ? sign << 23 : sign << 23 | (e - 64) << 16 | (b & 0x7FFFFF) >> 7;
}
static uint32_t Op(uint32_t op, uint32_t dest, uint32_t s1) { return op << 26 | dest << 21 | s1 << 12; }

// A quad across a 128x64 buffer textured with an 8x8 texture, s 0..1: the replacement, twice as wide, is sampled
// at its own size (8 pixels a texel, not 16), until the texture's bytes change.
static void TestReplacedDraw() {
    Pica p(HostOf);
    constexpr uint32_t kId = 0x1B, kDesc = 0xF | kId << 5 | kId << 14 | kId << 23;
    p.vs.swizzle[0] = kDesc;
    p.vs.code[0] = Op(0x13, 0x00, 0x00);  // mov o0, v0
    p.vs.code[1] = Op(0x13, 0x01, 0x01);  // mov o1, v1
    p.vs.code[2] = 0x22u << 26;           // end
    auto w = [&](uint32_t reg, uint32_t v) { p.WriteRegister(reg, v); };
    w(0x2BB, 0x10);
    w(0x242, 1);
    w(0x2BD, 3);
    w(0x04F, 2);
    w(0x050, 0x03020100);  // o0: position
    w(0x051, 0x1F1F0D0C);  // o1: texture coordinates 0
    w(0x041, ToF24(64));   // viewport 128x64
    w(0x043, ToF24(32));
    w(0x11E, 128 | 63 << 12 | 1 << 24);
    w(0x117, 0);
    w(0x11D, (kBase + 0x4000) >> 3);
    w(0x113, 0xF);
    w(0x107, 0xF00);
    for (uint32_t st : {0xC0u, 0xC8u, 0xD0u, 0xD8u, 0xF0u, 0xF8u}) w(st, 0x000F000F);
    w(0xC0, 0x00030003);  // stage 0: texture 0, replaced
    w(0x080, 1);
    w(0x082, 8 << 16 | 8);  // 8x8 RGBA8 at 0xC000, nearest
    w(0x083, 0);
    w(0x085, (kBase + 0xC000) >> 3);
    w(0x08E, 0);
    for (uint32_t y = 0; y < 8; ++y)
        for (uint32_t x = 0; x < 8; ++x) EncodeColor(Color::RGBA8, 0xFF000000 | x * 16, &g_mem[0xC000 + TiledOffset(x, y, 8, 4)]);
    auto quad = [&] {
        w(0x25E, 1 << 8);
        w(0x232, 0xF);
        static const float kCorners[4][3] = {{-1, -1, 0}, {1, -1, 1}, {-1, 1, 0}, {1, 1, 1}};
        for (const auto& v : kCorners) {
            const float pos[4] = {v[0], v[1], 0, 1}, uv[4] = {v[2], 0.5f, 0, 1};
            for (const float* a : {pos, uv}) {
                const uint32_t X = ToF24(a[0]), Y = ToF24(a[1]), Z = ToF24(a[2]), W = ToF24(a[3]);
                w(0x233, W << 8 | Z >> 16);
                w(0x234, (Z & 0xFFFF) << 16 | Y >> 8);
                w(0x235, (Y & 0xFF) << 24 | X);
            }
        }
    };
    auto pixel = [&](uint32_t x, uint32_t y) { return DecodeColor(Color::RGBA8, &g_mem[0x4000 + TiledOffset(x, y, 128, 4)]); };

    Pica::Replacement hd;
    hd.ready = false;  // still being read: the original is drawn
    hd.w = 16;
    hd.h = 16;
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x) hd.texels.push_back(0xFF000000 | uint32_t(x) * 16 << 8);  // green rising across
    int asked = 0;
    std::vector<uint8_t> original(&g_mem[0xC000], &g_mem[0xC000] + 256);
    p.replace_texture = [&](uint32_t format, int tw, int th, const uint8_t* data, const uint32_t*) -> const Pica::Replacement* {
        ++asked;
        return format == RGBA8 && tw == 8 && th == 8 && std::memcmp(data, original.data(), 256) == 0 ? &hd : nullptr;
    };
    quad();
    CHECK(asked == 1 && pixel(127, 10) == (0xFF000000 | 7 * 16));  // the original's last texel
    const BoundTexture plain = p.Bind(0);
    CHECK(plain.w == 8 && !(plain.id & BoundTexture::kReplaced));
    hd.ready = true;  // read: drawn from the next bind on, under another GPU cache key, without asking again
    const BoundTexture replaced = p.Bind(0);
    CHECK(replaced.w == 16 && replaced.id == (plain.id | BoundTexture::kReplaced));
    quad();
    bool ok = true;
    for (uint32_t x = 0; x < 128; ++x) ok = ok && pixel(x, 10) == (0xFF000000 | (x / 8) * 16 << 8);
    CHECK(ok && asked == 1);
    quad();
    CHECK(asked == 1);  // the cached texture keeps its replacement
    EncodeColor(Color::RGBA8, 0xFF000070, &g_mem[0xC000]);  // new bytes: decoded and asked again, not replaced
    quad();
    CHECK(asked == 2 && pixel(127, 10) == 0xFF000070);
}

int main() {
    TestCityHash();
    TestHashes();
    TestPackFolder();
    TestAsync();
    TestEvict();
    TestReplacedDraw();
    std::printf("unit_test_ctr_texture_pack: %d checks passed\n", g_checks);
    return 0;
}
