// Tests for src/ctr: a synthetic 3DS cartridge (NCSD + NCCH + exheader + ExeFS + RomFS) built here,
// with a .code compressed by the encoder below. No game data.
#undef NDEBUG
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include "ctr/cartridge.h"
#include "ctr/prepare.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

using namespace personarm::ctr;
namespace fs = std::filesystem;

static int g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

using Bytes = std::vector<uint8_t>;
static void Put32(Bytes& v, size_t o, uint32_t x) { if (v.size() < o + 4) v.resize(o + 4); std::memcpy(&v[o], &x, 4); }
static void Put64(Bytes& v, size_t o, uint64_t x) { if (v.size() < o + 8) v.resize(o + 8); std::memcpy(&v[o], &x, 8); }
static void PutStr(Bytes& v, size_t o, const char* s) { std::memcpy(&v[o], s, std::strlen(s)); }
static void Pad(Bytes& v, size_t align) { v.resize((v.size() + align - 1) / align * align); }

static std::string HexHash(const Sha256Hash& h) {
    std::string s;
    char b[3];
    for (uint8_t x : h) { std::snprintf(b, sizeof b, "%02x", x); s += b; }
    return s;
}

// Backward LZ77 encoder: greedy, the whole input compressed (no plain prefix).
static Bytes Compress(const Bytes& d) {
    const size_t n = d.size();
    Bytes rev;  // bytes in the order the decoder consumes them (from the end of the file backwards)
    size_t ctrl_at = 0;
    int bits = 8;
    for (size_t p = n; p > 0;) {
        if (bits == 8) { ctrl_at = rev.size(); rev.push_back(0); bits = 0; }
        size_t best = 0, best_dist = 0;
        for (size_t dist = 3; dist <= 0x1002 && p - 1 + dist < n; ++dist) {
            size_t len = 0;
            while (len < 18 && len < p && d[p - 1 - len] == d[p - 1 - len + dist]) ++len;
            if (len > best) { best = len; best_dist = dist; }
        }
        if (best >= 3) {
            uint16_t v = uint16_t((best - 3) << 12 | (best_dist - 3));
            rev[ctrl_at] |= uint8_t(0x80 >> bits);
            rev.push_back(uint8_t(v >> 8));
            rev.push_back(uint8_t(v));
            p -= best;
        } else {
            rev.push_back(d[--p]);
        }
        ++bits;
    }
    Bytes out(rev.rbegin(), rev.rend());
    Pad(out, 4);
    const size_t header_len = out.size() - rev.size() + 8;
    const size_t total = out.size() + 8;
    Put32(out, out.size(), uint32_t(header_len << 24 | total));
    Put32(out, out.size(), uint32_t(n - total));
    return out;
}

static Bytes Utf16(const std::string& s) {
    Bytes b;
    for (unsigned char c : s) { b.push_back(c); b.push_back(0); }
    return b;
}

// RomFS level 3 with /a.txt and /sub/b.bin, wrapped in an IVFC header (master hash 0x20, 4 KiB blocks).
static Bytes MakeRomFs(const Bytes& a, const Bytes& b) {
    Bytes dirs, files;
    auto entry = [](Bytes& t, std::vector<uint32_t> head, const std::string& name) {
        size_t o = t.size();
        for (uint32_t w : head) Put32(t, t.size(), w);
        Bytes n = Utf16(name);
        Put32(t, t.size(), uint32_t(n.size()));
        t.insert(t.end(), n.begin(), n.end());
        Pad(t, 4);
        return uint32_t(o);
    };
    const uint32_t none = 0xFFFFFFFF;
    entry(dirs, {0, none, 0x18, 0, none}, "");             // root: child at 0x18, first file at 0
    const uint32_t sub_file = 0x20 + 12;                    // after "a.txt" (10 bytes, padded to 12)
    entry(dirs, {0, none, none, sub_file, none}, "sub");
    auto file = [&](uint32_t parent, uint64_t off, uint64_t size, const std::string& name) {
        size_t o = files.size();
        Put32(files, o, parent); Put32(files, o + 4, none); Put64(files, o + 8, off); Put64(files, o + 16, size);
        Put32(files, o + 24, none);
        Bytes n = Utf16(name);
        Put32(files, o + 28, uint32_t(n.size()));
        files.insert(files.end(), n.begin(), n.end());
        Pad(files, 4);
    };
    file(0, 0, a.size(), "a.txt");
    CHECK(files.size() == sub_file);
    file(0x18, 0x10, b.size(), "b.bin");

    Bytes l3(0x28);
    Put32(l3, 0, 0x28);
    Put32(l3, 0x0C, uint32_t(l3.size())); Put32(l3, 0x10, uint32_t(dirs.size()));
    l3.insert(l3.end(), dirs.begin(), dirs.end());
    Put32(l3, 0x1C, uint32_t(l3.size())); Put32(l3, 0x20, uint32_t(files.size()));
    l3.insert(l3.end(), files.begin(), files.end());
    Pad(l3, 0x10);
    Put32(l3, 0x24, uint32_t(l3.size()));
    const size_t data = l3.size();
    l3.insert(l3.end(), a.begin(), a.end());
    l3.resize(data + 0x10);
    l3.insert(l3.end(), b.begin(), b.end());

    Bytes r(0x1000);
    PutStr(r, 0, "IVFC");
    Put32(r, 4, 0x10000);
    Put32(r, 8, 0x20);
    Put32(r, 0x4C, 12);
    r.insert(r.end(), l3.begin(), l3.end());
    Pad(r, 0x200);
    return r;
}

struct Image {
    Bytes bytes;
    size_t code_at = 0;  // .code data offset in the image
};

static Bytes CodeBody() {
    Bytes c(3 * 0x1000 + 0x123);
    for (size_t i = 0; i < c.size(); ++i) c[i] = uint8_t((i % 97) * 3 + (i / 1000));
    return c;
}

static Image MakeImage(bool encrypted) {
    Bytes ex(0x800);
    PutStr(ex, 0, "TESTAPP");
    ex[0xD] = 1;  // compressed .code
    Put32(ex, 0x10, 0x00100000); Put32(ex, 0x14, 2); Put32(ex, 0x18, 0x1F00);   // text
    Put32(ex, 0x1C, 0x4000);                                                      // stack
    Put32(ex, 0x20, 0x00102000); Put32(ex, 0x24, 1); Put32(ex, 0x28, 0x800);    // rodata
    Put32(ex, 0x30, 0x00103000); Put32(ex, 0x34, 1); Put32(ex, 0x38, 0x123);    // data
    Put32(ex, 0x3C, 0x5000);                                                      // bss
    Put64(ex, 0x40, 0x0004013000001502ull);
    Put64(ex, 0x200, 0x0004000000ABCD00ull);
    PutStr(ex, 0x250, "fs:USER"); PutStr(ex, 0x258, "gsp::Gpu"); PutStr(ex, 0x260, "hid:USER");
    for (int i = 0; i < 28; ++i) Put32(ex, 0x370 + i * 4, 0xFFFFFFFF);
    Put32(ex, 0x370, 0xF0000000 | 0x3);                 // svcs 0x00, 0x01
    Put32(ex, 0x374, 0xF1000000 | 0x1);                 // svc 0x18
    Put32(ex, 0x378, 0xFC000000 | 0x0221);              // kernel 2.33
    Put32(ex, 0x37C, 0xFE000000 | 0x200);               // 512 handles
    Put32(ex, 0x380, 0xFF000000 | 0x200);               // flags (memory type 2)
    Put32(ex, 0x384, 0xFFE00000 | 0x1EC00);             // IO page 0x1EC00000
    Put32(ex, 0x388, 0xFF800000 | 0x1FF50);             // range start
    Put32(ex, 0x38C, 0xFF800000 | 0x1FF58);             // range end

    const Bytes code = Compress(CodeBody());
    const Bytes icon(0x80, 0x5A);
    Bytes exefs(0x200);
    PutStr(exefs, 0, ".code"); Put32(exefs, 12, uint32_t(code.size()));
    exefs.insert(exefs.end(), code.begin(), code.end());
    Pad(exefs, 0x200);
    PutStr(exefs, 16, "icon"); Put32(exefs, 24, uint32_t(exefs.size() - 0x200)); Put32(exefs, 28, uint32_t(icon.size()));
    exefs.insert(exefs.end(), icon.begin(), icon.end());
    Pad(exefs, 0x200);
    auto h0 = Sha256(code.data(), code.size()), h1 = Sha256(icon.data(), icon.size());
    std::memcpy(&exefs[0x200 - 0x20], h0.data(), 32);
    std::memcpy(&exefs[0x200 - 0x40], h1.data(), 32);

    const Bytes romfs = MakeRomFs({'h', 'e', 'l', 'l', 'o'}, Bytes(0x30, 0xB7));

    Bytes ncch(0x200);
    PutStr(ncch, 0x100, "NCCH");
    Put64(ncch, 0x118, 0x0004000000ABCD00ull);
    PutStr(ncch, 0x150, "CTR-P-TEST");
    auto eh = Sha256(ex.data(), 0x400);
    std::memcpy(&ncch[0x160], eh.data(), 32);
    Put32(ncch, 0x180, 0x400);
    ncch[0x188 + 7] = encrypted ? 0 : 0x4;
    ncch.insert(ncch.end(), ex.begin(), ex.end());
    Pad(ncch, 0x200);
    Put32(ncch, 0x1A0, uint32_t(ncch.size() / 0x200)); Put32(ncch, 0x1A4, uint32_t(exefs.size() / 0x200));
    const size_t code_in_ncch = ncch.size() + 0x200;
    ncch.insert(ncch.end(), exefs.begin(), exefs.end());
    Put32(ncch, 0x1B0, uint32_t(ncch.size() / 0x200)); Put32(ncch, 0x1B4, uint32_t(romfs.size() / 0x200));
    ncch.insert(ncch.end(), romfs.begin(), romfs.end());
    Put32(ncch, 0x104, uint32_t(ncch.size() / 0x200));

    Image img;
    img.bytes.resize(0x4000);
    PutStr(img.bytes, 0x100, "NCSD");
    Put32(img.bytes, 0x104, uint32_t((0x4000 + ncch.size()) / 0x200));
    Put32(img.bytes, 0x120, 0x4000 / 0x200);
    Put32(img.bytes, 0x124, uint32_t(ncch.size() / 0x200));
    img.bytes.insert(img.bytes.end(), ncch.begin(), ncch.end());
    img.code_at = 0x4000 + code_in_ncch;
    return img;
}

static std::string Write(const Bytes& b, const char* name) {
    std::ofstream(name, std::ios::binary).write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
    return name;
}

static void TestSha256() {
    CHECK(HexHash(Sha256(nullptr, 0)) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(HexHash(Sha256(reinterpret_cast<const uint8_t*>("abc"), 3)) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const char* s = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    CHECK(HexHash(Sha256(reinterpret_cast<const uint8_t*>(s), std::strlen(s))) == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

static void TestCompression() {
    const Bytes body = CodeBody();
    const Bytes c = Compress(body);
    CHECK(c.size() < body.size() / 2);
    Bytes out;
    std::string err;
    CHECK(DecompressCode(c, &out, &err));
    CHECK(out == body);
    Bytes bad = c;
    Put32(bad, bad.size() - 8, 0x04000010);  // header shorter than the footer
    CHECK(!DecompressCode(bad, &out, &err));
    CHECK(!DecompressCode(Bytes(4), &out, &err));
}

static void TestImage() {
    Image img = MakeImage(false);
    Cartridge c;
    std::string err;
    CHECK(c.Open(Write(img.bytes, "ctr_test.cci"), &err));
    CHECK(c.program_id == 0x0004000000ABCD00ull && c.product_code == "CTR-P-TEST");
    CHECK(c.part_offset[0] == 0x4000);
    CHECK(c.exheader_hash_ok);
    const ExHeader& x = c.exheader;
    CHECK(x.name == "TESTAPP" && x.CodeCompressed());
    CHECK(x.text.address == 0x00100000 && x.text.pages == 2 && x.text.size == 0x1F00);
    CHECK(x.ro.address == 0x00102000 && x.data.size == 0x123);
    CHECK(x.stack_size == 0x4000 && x.bss_size == 0x5000);
    CHECK(x.dependencies.size() == 1 && x.dependencies[0] == 0x0004013000001502ull);
    CHECK(x.services == (std::vector<std::string>{"fs:USER", "gsp::Gpu", "hid:USER"}));
    CHECK(x.svcs == (std::vector<int>{0x00, 0x01, 0x18}));
    CHECK(x.kernel_version == 0x0221 && x.handle_table_size == 0x200 && x.kernel_flags == 0x200);
    CHECK(x.mappings == (std::vector<std::string>{"io 0x1EC00000", "range 0x1FF50000-0x1FF58000"}));

    CHECK(c.exefs.size() == 2 && c.exefs[0].name == ".code" && c.exefs[1].name == "icon");
    Bytes d;
    CHECK(c.ReadExeFsFile("icon", &d, &err) && d == Bytes(0x80, 0x5A));
    CHECK(!c.ReadExeFsFile("banner", &d, &err));
    CHECK(c.ReadCode(&d, &err));
    CHECK(d == CodeBody());

    CHECK(c.romfs.size() == 2);
    CHECK(c.romfs[0].path == "/a.txt" && c.romfs[0].size == 5);
    CHECK(c.romfs[1].path == "/sub/b.bin" && c.romfs[1].size == 0x30);
    CHECK(c.ReadRomFsFile("/a.txt", &d, &err) && d == (Bytes{'h', 'e', 'l', 'l', 'o'}));
    CHECK(c.ReadRomFsFile("/sub/b.bin", &d, &err) && d == Bytes(0x30, 0xB7));
    CHECK(!c.ReadRomFsFile("/nope", &d, &err));
}

static void TestBadImages() {
    std::string err;
    {   // corrupted .code: hash check fails
        Image img = MakeImage(false);
        img.bytes[img.code_at + 5] ^= 0xFF;
        Cartridge c;
        CHECK(c.Open(Write(img.bytes, "ctr_test_hash.cci"), &err));
        Bytes d;
        CHECK(!c.ReadCode(&d, &err) && err.find("SHA-256") != std::string::npos);
    }
    {   // truncated file
        Image img = MakeImage(false);
        img.bytes.resize(img.bytes.size() - 0x400);
        Cartridge c;
        CHECK(!c.Open(Write(img.bytes, "ctr_test_trunc.cci"), &err) && err.find("truncated") != std::string::npos);
    }
    {   // encrypted: refused
        Image img = MakeImage(true);
        Cartridge c;
        CHECK(!c.Open(Write(img.bytes, "ctr_test_enc.cci"), &err) && err.find("encrypted") != std::string::npos);
    }
    {   // not a cartridge
        Cartridge c;
        CHECK(!c.Open(Write(Bytes(0x400), "ctr_test_zero.cci"), &err) && err.find("NCSD") != std::string::npos);
        CHECK(!c.Open("ctr_test_missing.cci", &err));
    }
    {   // RomFS directory that is its own sibling: the walk stops instead of looping
        Image img = MakeImage(false);
        const size_t romfs = img.bytes.size() - MakeRomFs({'h', 'e', 'l', 'l', 'o'}, Bytes(0x30, 0xB7)).size();
        const size_t l3 = romfs + 0x1000;
        uint32_t dir_table = 0;
        std::memcpy(&dir_table, &img.bytes[l3 + 0x0C], 4);
        Put32(img.bytes, l3 + dir_table + 0x18 + 4, 0x18);
        Cartridge c;
        CHECK(!c.Open(Write(img.bytes, "ctr_test_loop.cci"), &err) && err.find("RomFS") != std::string::npos);
    }
    for (const char* f : {"ctr_test.cci", "ctr_test_hash.cci", "ctr_test_trunc.cci", "ctr_test_enc.cci", "ctr_test_zero.cci", "ctr_test_loop.cci"})
        fs::remove(f);
}

// The pure parts of personarm_ctr prepare (src/ctr/prepare.h); the build itself needs the game and is not run here.
static void TestPrepare() {
    std::string err;
    {   // image check: the right title with good hashes, then a wrong title, then a damaged .code
        Image img = MakeImage(false);
        Cartridge c;
        CHECK(c.Open(Write(img.bytes, "ctr_test_prep.cci"), &err));
        CHECK(CheckImage(c, 0x0004000000ABCD00ull, &err));
        CHECK(!CheckImage(c, kSmt4TitleId, &err) && err.find("00040000000E5C00") != std::string::npos && err.find("TESTAPP") != std::string::npos);
        img.bytes[img.code_at + 5] ^= 0xFF;
        Cartridge bad;
        CHECK(bad.Open(Write(img.bytes, "ctr_test_prep_bad.cci"), &err));
        CHECK(!CheckImage(bad, 0x0004000000ABCD00ull, &err) && err.find("SHA-256") != std::string::npos);
    }
    fs::remove("ctr_test_prep.cci");
    fs::remove("ctr_test_prep_bad.cci");
    // the four images prepare takes; only the USA release has the enhancements
    CHECK(FindCtrTitle(kSmt4TitleId)->enhancements && !FindCtrTitle(0x000400000019A200ull)->enhancements && !FindCtrTitle(0x0004000000ABCD00ull));
    CHECK(TotalPercent(1, 0) == 0 && TotalPercent(3, 100) == 100);
    CHECK(TotalPercent(2, 0) == 2 && TotalPercent(2, 100) == 57 && TotalPercent(3, 50) == 78);
    CHECK(TotalPercent(9, 200) == 100 && TotalPercent(0, -5) == 0);
    {   // the cache key: the same inputs, the same key; any input changed, another key
        const std::vector<std::pair<std::string, std::string>> ov = {{"a.c", "int a;"}};
        const std::string k = CacheKey(kSmt4TitleId, "ab12", ov);
        CHECK(k.size() == 64 && k == CacheKey(kSmt4TitleId, "ab12", ov));
        CHECK(k != CacheKey(kSmt4TitleId, "ab13", ov) && k != CacheKey(kSmt4TitleId + 1, "ab12", ov));
        CHECK(k != CacheKey(kSmt4TitleId, "ab12", {{"a.c", "int b;"}}) && k != CacheKey(kSmt4TitleId, "ab12", {{"b.c", "int a;"}}));
        CHECK(k != CacheKey(kSmt4TitleId, "ab12", {}));
        CHECK(k == CacheKey(kSmt4TitleId, "ab12", ov, {}) && k != CacheKey(kSmt4TitleId, "ab12", ov, {0x00100FC9u}));
    }
    {   // hints: Zakuro's file read as it is, ours merged into it, written again only when something is new
        const fs::path f = fs::temp_directory_path() / "prm_ctr_test.hints";
        std::ofstream(f, std::ios::binary) << "# where Zakuro interpreted\n001003C1\n  0x00100403\n\nxyz\n001003C1\n";
        CHECK((ReadHints(f) == std::vector<uint32_t>{0x001003C1u, 0x00100403u}));
        CHECK(!AddHints(f, {0x00100403u}) && AddHints(f, {0x00100FC9u, 0x001003C1u}));
        CHECK((ReadHints(f) == std::vector<uint32_t>{0x001003C1u, 0x00100403u, 0x00100FC9u}));
        fs::remove(f);
        CHECK(ReadHints(f).empty() && AddHints(f, {0x00200000u}) && ReadHints(f) == std::vector<uint32_t>{0x00200000u});
        fs::remove(f);
    }
    {   // what is built in: the recompiler's pin and our header
        const std::string pin = kRecompilerCommit, header = reinterpret_cast<const char*>(kRecompHeader);
        CHECK(pin.size() == 40 && pin.find_first_not_of("0123456789abcdef") == std::string::npos);
        CHECK(header.find("#define RECOMP_ABI 4") != std::string::npos && header.find("prm_bswap32") != std::string::npos);
    }
    CHECK(IsInside("a/b/c", "a/b") && IsInside("a/b", "a/b/") && IsInside("a/b/../b/c", "a/b"));
    CHECK(!IsInside("a/bc", "a/b") && !IsInside("a", "a/b"));
#ifdef _WIN32
    CHECK(IsInside("C:/Games/SMT/out", "c:/games/smt") && IsInside("D:/x", "D:/"));
#endif
}

// The enhancements' patches on a synthetic piece of generated code: only the instruction after the anchor
// changes, the hooks are declared once before the first function, and code that moved is refused.
static void TestCodePatches() {
    const std::string generated =
        "#include \"recomp.h\"\n\nvoid f_0018CF00(Context *ctx) {\n/* 0018CF84 E0817000 */\n    uint32_t m = reg0_;\n"
        "    reg7_ = reg1_ + m;\n/* 0018CF88 E5847000 */\n    uint32_t m = reg0_;\n}\n"
        "void f_0018D100(Context *ctx) {\n/* 0018D190 E5900000 */\n    uint32_t v = mem_read32(ctx, oa);\n}\n";
    std::string text = generated, err;
    CHECK(ApplyCodePatch(&text, kCodePatches[0], &err));
    CHECK(ApplyCodePatch(&text, kCodePatches[1], &err));
    CHECK(text.find("/* 0018CF84 E0817000 */\n    uint32_t m = smt4_boost_exp(ctx, reg0_);") != std::string::npos);
    CHECK(text.find("/* 0018CF88 E5847000 */\n    uint32_t m = reg0_;") != std::string::npos);
    CHECK(text.find("smt4_boost_demon_exp(ctx, oa);") != std::string::npos);
    const size_t decl = text.find("extern uint32_t smt4_talk_debug");
    CHECK(decl != std::string::npos && decl < text.find("void f_") && text.find("extern uint32_t smt4_talk_debug", decl + 1) == std::string::npos);
    std::string moved = generated;
    moved.replace(moved.find("reg0_;\n    reg7_"), 5, "reg2_");
    CHECK(!ApplyCodePatch(&moved, kCodePatches[0], &err) && err.find("not the expected one") != std::string::npos);
    std::string none = generated;
    CHECK(!ApplyCodePatch(&none, kCodePatches[4], &err) && err.find("is not in the code") != std::string::npos);
    for (const CodePatch& p : kCodePatches) CHECK(std::string(p.new_text).find("smt4_") != std::string::npos);
    std::string end = "\nvoid f_002D1DA0(Context *ctx) {\n    /* 002D27EC E28DD01C */\n    {\n    uint32_t b = 0x0000001Cu;\n    }\n}\n";
    CHECK(ApplyCodePatch(&end, kCodePatches[6], &err) && end.find("smt4_camera(ctx, 0x002D27ECu);\n    }") != std::string::npos);
}

// Our recomp.h and libtcc on a synthetic piece of generated code (no game data): the compiled library loads,
// exports the tables, and its function does guest loads and stores through the page table and the host,
// bswap, clz, sqrtf / sqrt like the C library, a code patch with its hook in an override, a big frame (__chkstk
// on Win64) and a struct copy (memcpy).
// recomp.h's layout, as a host sees it (src/ctr/recomp.h)
struct Context;
struct Host {
    uint8_t (*read8)(Context*, uint32_t);
    uint16_t (*read16)(Context*, uint32_t);
    uint32_t (*read32)(Context*, uint32_t);
    void (*write8)(Context*, uint32_t, uint8_t);
    void (*write16)(Context*, uint32_t, uint16_t);
    void (*write32)(Context*, uint32_t, uint32_t);
    void (*interpret)(Context*, uint32_t, uint32_t);
    void (*(*lookup)(Context*, uint32_t))(Context*);
};
struct Context {
    uint32_t r[16];
    uint8_t n, z, c, v, q, thumb, ge, exclusive;
    int32_t budget;
    uint32_t exit, svc, depth, exclusive_address, tls;
    uint8_t* const* read_pages;
    uint8_t* const* write_pages;
    uint32_t* vfp;
    uint32_t* fpscr;
    const Host* host;
    void* user;
};
struct Entry { uint32_t address; void (*code)(Context*); };
static uint32_t TestRead32(Context*, uint32_t a) { return a == 0x5000 ? 0xCAFEF00Du : 0; }
static void TestCompile() {
    const fs::path dir = fs::temp_directory_path() / "prm_ctr_compile_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "hand");
    auto put = [&](const fs::path& p, const std::string& text) { std::ofstream(dir / p, std::ios::binary) << text; };
    put("recomp.h", "#error the generated header must be replaced by ours\n");
    put("functions.h", "void f_00100000(Context *ctx);\n");
    put("overrides.h", "#include \"recomp.h\"\n#include \"functions.h\"\n");
    put("code000.c",
        "#include \"recomp.h\"\n#include \"functions.h\"\n\n"
        "void f_00100000(Context *ctx) {\n    uint32_t reg0_ = ctx->r[0];\n"
        "/* 0018CF84 E0817000 */\n    uint32_t m = reg0_;\n    ctx->r[6] = m;\n"
        "    ctx->r[0] = __builtin_bswap32(mem_read32(ctx, 0x1000));\n    ctx->r[1] = __builtin_clz(ctx->r[2]);\n"
        "    ctx->r[3] = mem_read32(ctx, 0x5000);\n    mem_write16(ctx, 0x1006, 0xBEEF);\n"
        // the macros' slow paths: a word across a page end, spans that do not fit or have no page
        "    ctx->r[5] = mem_read32(ctx, 0x1FFE) + 2 * (mem_read_span(ctx, 0x1FF0, 32) == 0) + 4 * (mem_write_span(ctx, 0x5000, 4) == 0)\n"
        "              + 8 * (mem_write_span(ctx, 0x1FF0, 16) == (uint8_t *)ctx->write_pages[1] + 0xFF0);\n"
        "    ctx->vfp[1] = vfp_to_s(ctx, sqrtf(vfp_from_s(ctx->vfp[0])));\n    VFP_SET_D(ctx->vfp[2], ctx->vfp[3], sqrt(2.0));\n"
        "    volatile uint8_t big[8192];\n    big[100] = 7;\n    Context copy = *ctx;\n    ctx->r[4] = big[100] + copy.r[2];\n"
        // the recompiler's instruction blocks, which prepare simplifies: a compare, then two loads in their order
        "    uint32_t reg2_ = ctx->r[2], reg9_ = 3;\n    uint8_t flag_n_ = 0, flag_z_ = 0, flag_c_ = 0, flag_v_ = 0;\n"
        "    {\n    uint32_t b = 0x00000005u;\n    uint32_t a = reg9_;\n    uint32_t r = a - b;\n    flag_n_ = r >> 31; flag_z_ = r == 0;\n"
        "    flag_c_ = a >= b; flag_v_ = ((a ^ b) & (a ^ r)) >> 31;\n    reg9_ = r;\n    }\n"
        "    { uint32_t base = reg2_, oa = base - 0xF000u;\n    uint32_t lo = mem_read32(ctx, oa), hi = mem_read32(ctx, oa + 4); reg2_ = lo; reg9_ = hi + reg9_; }\n"
        "    ctx->r[7] = reg9_;\n    ctx->r[8] = reg2_;\n    ctx->r[9] = flag_n_ | flag_z_ << 1 | flag_c_ << 2 | flag_v_ << 3;\n}\n"
        // the byte operations' fast forms against the lane by lane ones, results and GE flags
        "RECOMP_EXPORT uint32_t media_check(void) {\n    Context c;\n    uint32_t bad = 0, x = 12345;\n"
        "    static const int ops[6][2] = {{5, 4}, {6, 4}, {7, 4}, {5, 7}, {6, 7}, {1, 7}};\n"
        "    for (int i = 0; i < 40000; i++) {\n        x = x * 1103515245u + 12345u; uint32_t a = x;\n"
        "        x = x * 1103515245u + 12345u; uint32_t b = x;\n"
        "        if (i % 4 == 1) a &= 0xF0F0F0F0u; else if (i % 4 == 2) b = ~a; else if (i % 4 == 3) b = a ^ 0x80808080u;\n"
        "        for (int k = 0; k < 6; k++) {\n            c.ge = 0; uint32_t f = media_parallel(&c, ops[k][0], ops[k][1], a, b); uint8_t g = c.ge;\n"
        "            c.ge = 0; uint32_t r = media_parallel_lanes(&c, ops[k][0], ops[k][1], a, b);\n            bad += f != r || g != c.ge;\n        }\n"
        "        c.ge = (uint8_t)(x & 15); uint32_t s = media_select(&c, a, b), e = 0;\n"
        "        for (int j = 0; j < 4; j++) e |= ((c.ge >> j) & 1 ? a : b) & (0xFFu << (8 * j));\n        bad += s != e;\n    }\n    return bad;\n}\n");
    put("entries.c",
        "#include \"recomp.h\"\n#include \"functions.h\"\n"
        "RECOMP_EXPORT const uint32_t recomp_abi = RECOMP_ABI;\nRECOMP_EXPORT const uint32_t recomp_entry_count = 1;\n"
        "RECOMP_EXPORT const Entry recomp_entries[] = {{0x00100000u, f_00100000}};\n");
    put("hand/boost.c", "#include <stdint.h>\n#include <string.h>\n#include <time.h>\n#include \"overrides.h\"\n"
                        // the steady clock as games/smt4/overrides read it
                        "#ifdef _WIN32\nunsigned long long __stdcall GetTickCount64(void);\n"
                        "static uint64_t now_ms(void) { return GetTickCount64(); }\n#else\n"
                        "static uint64_t now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);\n"
                        "  return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u; }\n#endif\n"
                        "uint32_t smt4_boost_exp(Context *ctx, uint32_t gain) { (void)ctx; return gain * 3 + (now_ms() ? 0 : 1000); }\n");
#ifdef _WIN32
    const fs::path lib = dir / "test.dll";
#else
    const fs::path lib = dir / "test.so";
#endif
    int patched = -1, last = -1;
    std::string err;
    const bool ok = CompileGameCode(dir, lib, &patched, [&](int p) { last = p; }, &err);
    if (!ok && err.find("has no compiler") != std::string::npos) {
        std::cout << "(no libtcc in this build: compile test skipped)\n";
        fs::remove_all(dir, ec);
        return;
    }
    if (!ok) std::fprintf(stderr, "%s\n", err.c_str());
    CHECK(ok && patched == 1 && last == 100 && fs::is_regular_file(lib));
#ifdef _WIN32
    HMODULE h = LoadLibraryW(lib.wstring().c_str());
    auto sym = [&](const char* n) { return h ? reinterpret_cast<void*>(GetProcAddress(h, n)) : nullptr; };
#else
    void* h = dlopen(lib.c_str(), RTLD_NOW);
    auto sym = [&](const char* n) { return h ? dlsym(h, n) : nullptr; };
#endif
    CHECK(h != nullptr);
    const auto* abi = static_cast<const uint32_t*>(sym("recomp_abi"));
    const auto* entries = static_cast<const Entry*>(sym("recomp_entries"));
    const auto media_check = reinterpret_cast<uint32_t (*)()>(sym("media_check"));
    CHECK(media_check && media_check() == 0);
    CHECK(abi && *abi == 4 && entries && entries[0].address == 0x00100000u);
    if (entries) {
        static uint8_t page[4096];
        static uint8_t* pages[1u << 20];
        pages[1] = page;
        page[0] = 0x44; page[1] = 0x33; page[2] = 0x22; page[3] = 0x11;
        Host host{};
        host.read32 = TestRead32;
        uint32_t vfp[32] = {}, fpscr = 0;
        float two = 2.0f;
        std::memcpy(&vfp[0], &two, 4);
        Context ctx{};
        ctx.r[0] = 5;
        ctx.r[2] = 0x00010000u;
        ctx.read_pages = ctx.write_pages = pages;
        ctx.vfp = vfp;
        ctx.fpscr = &fpscr;
        ctx.host = &host;
        entries[0].code(&ctx);
        CHECK(ctx.r[6] == 15 && ctx.r[0] == 0x44332211u && ctx.r[1] == 15 && ctx.r[3] == 0xCAFEF00Du);
        CHECK(page[6] == 0xEF && page[7] == 0xBE && ctx.r[4] == 7 + 0x00010000u && ctx.r[5] == 14);
        float f;
        std::memcpy(&f, &vfp[1], 4);
        double d;
        const uint64_t bits = vfp[2] | uint64_t(vfp[3]) << 32;
        std::memcpy(&d, &bits, 8);
        CHECK(f == std::sqrt(2.0f) && d == std::sqrt(2.0));
        CHECK(ctx.r[7] == 0xBEEEFFFEu && ctx.r[8] == 0x11223344u && ctx.r[9] == 1);
    }
#ifdef _WIN32
    if (h) FreeLibrary(h);
#else
    if (h) dlclose(h);
#endif
    fs::remove_all(dir, ec);
}

// prepare's rewrite of the generated C (SimplifyGeneratedC): temporaries folded, side effects kept in order,
// anything else left as it is
static void TestSimplify() {
    CHECK(SimplifyGeneratedC("    {\n    uint32_t b = 0x00000010u;\n    uint32_t a = reg0_;\n    uint32_t r = a + b;\n    reg0_ = r;\n    }\n") ==
          "    {\n    reg0_ = ((uint32_t)(reg0_ + 0x00000010u));\n    }\n");
    CHECK(SimplifyGeneratedC("    {\n    uint32_t m = reg4_;\n    uint32_t b = m;\n    uint32_t r = b;\n    reg6_ = r;\n    }\n") ==
          "    {\n    reg6_ = reg4_;\n    }\n");
    // a result read four times stays a variable; its operands do not
    CHECK(SimplifyGeneratedC("{ uint32_t b = 0x1u; uint32_t a = reg0_; uint32_t r = a - b; flag_n_ = r >> 31; flag_z_ = r == 0; "
                             "flag_c_ = a >= b; flag_v_ = ((a ^ b) & (a ^ r)) >> 31; reg0_ = r; }") ==
          "{\n    uint32_t r = reg0_ - 0x1u;\n    flag_n_ = r >> 31;\n    flag_z_ = r == 0;\n    flag_c_ = reg0_ >= 0x1u;\n"
          "    flag_v_ = ((reg0_ ^ 0x1u) & (reg0_ ^ r)) >> 31;\n    reg0_ = r;\n    }");
    // a load into the statement that uses it, its address read again (mem_read32_p)
    CHECK(SimplifyGeneratedC("{ uint32_t base = reg4_, oa = base + 0x4u;\n    uint32_t v = mem_read32(ctx, oa);\n    reg0_ = v; }") ==
          "{\n    reg0_ = ((uint32_t)(mem_read32_p(ctx, ((uint32_t)(reg4_ + 0x4u)))));\n    }");
    // two loads keep their order: the first stays where it is, as the second's load comes between it and its use
    const std::string two = SimplifyGeneratedC("{ uint32_t lo = mem_read32(ctx, reg1_), hi = mem_read32(ctx, reg2_); reg3_ = lo; reg4_ = hi; }");
    CHECK(two.find("uint32_t lo = mem_read32_p(ctx, reg1_)") != std::string::npos && two.find("reg4_ = ((uint32_t)(mem_read32_p(ctx, reg2_)))") != std::string::npos &&
          two.find("reg1_") < two.find("reg2_"));
    // an operand assigned before a later use is not moved past the assignment
    CHECK(SimplifyGeneratedC("{ uint32_t a = reg0_; reg0_ = 0x1u; reg1_ = a; }") == "{\n    uint32_t a = reg0_;\n    reg0_ = 0x1u;\n    reg1_ = a;\n    }");
    // left alone: a macro's braces, a label, a store through a pointer, a block of other types
    for (const char* same : {"#define SYNC_OUT() do { uint32_t x = reg0_; ctx->r[0] = x; } while (0)\n",
                             "{ uint32_t a = reg0_; L_00100000: reg1_ = a; }", "{ uint32_t v = reg0_; ctx->r[1] = v; }",
                             "{ uint64_t p = (uint64_t)reg0_ * reg1_; reg2_ = (uint32_t)p; }", "{ reg0_ = reg1_; }"})
        CHECK(SimplifyGeneratedC(same) == same);
    // only addresses without side effects are read twice
    CHECK(SimplifyGeneratedC("    mem_write16(ctx, reg1_ + 2, reg3_);\n    reg0_ = mem_read8(ctx, ctx->r[1]);\n") ==
          "    mem_write16_p(ctx, reg1_ + 2, reg3_);\n    reg0_ = mem_read8(ctx, ctx->r[1]);\n");
}

int main() {
    TestSha256();
    TestCompression();
    TestImage();
    TestBadImages();
    TestPrepare();
    TestCodePatches();
    TestSimplify();
    TestCompile();
    std::cout << "ctr tests passed (" << g_checks << " checks)\n";
    return 0;
}
