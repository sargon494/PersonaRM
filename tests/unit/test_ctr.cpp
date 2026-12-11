// Tests for src/ctr: a synthetic 3DS cartridge (NCSD + NCCH + exheader + ExeFS + RomFS) built here,
// with a .code compressed by the encoder below. No game data.
#undef NDEBUG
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
    const std::string toml = "[package]\nname = \"smt4\"\n[package.metadata.personarm]\n"
                             "recompiler = \"https://example.org/r\"\n  recompiler-commit=\"abc123\"\n";
    CHECK(TomlString(toml, "recompiler") == "https://example.org/r");
    CHECK(TomlString(toml, "recompiler-commit") == "abc123");
    CHECK(TomlString(toml, "missing").empty() && TomlString("recompiler = 3", "recompiler").empty());
    {   // the pins in the repository's game crate
        std::ifstream f(fs::u8path(PERSONARM_SOURCE_DIR) / "games" / "smt4" / "Cargo.toml");
        std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        const std::string pin = TomlString(text, "recompiler-commit");
        CHECK(pin.size() == 40 && pin.find_first_not_of("0123456789abcdef") == std::string::npos);
        CHECK(text.find("rev = \"") != std::string::npos);
    }
    CHECK(TotalPercent(1, 0) == 0 && TotalPercent(5, 100) == 100);
    CHECK(TotalPercent(4, 0) == 10 && TotalPercent(4, 50) == 45 && TotalPercent(4, 100) == 80);
    CHECK(TotalPercent(9, 200) == 100 && TotalPercent(0, -5) == 0);
    int d = 0, t = 0;
    CHECK(ParseCompiled("compiled 52 of 173", &d, &t) && d == 52 && t == 173);
    CHECK(ParseCompiled("compiled 173 of 173 ", &d, &t));
    CHECK(!ParseCompiled("compiled 1 of 0", &d, &t) && !ParseCompiled("compiling code030.c", &d, &t));
    CHECK(!ParseCompiled("compiled 1 of 2 files", &d, &t));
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
}

int main() {
    TestSha256();
    TestCompression();
    TestImage();
    TestBadImages();
    TestPrepare();
    TestCodePatches();
    std::cout << "ctr tests passed (" << g_checks << " checks)\n";
    return 0;
}
