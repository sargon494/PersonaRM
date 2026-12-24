#include "ctr/cartridge.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace personarm::ctr {

// ── SHA-256 (FIPS 180-4) ────────────────────────────────────────────────

Sha256Hash Sha256(const uint8_t* data, size_t size) {
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    auto rotr = [](uint32_t x, int n) { return (x >> n) | (x << (32 - n)); };
    auto block = [&](const uint8_t* p) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) w[i] = uint32_t(p[i * 4]) << 24 | p[i * 4 + 1] << 16 | p[i * 4 + 2] << 8 | p[i * 4 + 3];
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    };
    size_t full = size / 64 * 64;
    for (size_t i = 0; i < full; i += 64) block(data + i);
    uint8_t tail[128] = {};
    size_t rest = size - full;
    if (rest) std::memcpy(tail, data + full, rest);
    tail[rest] = 0x80;
    size_t tail_len = rest < 56 ? 64 : 128;
    uint64_t bits = uint64_t(size) * 8;
    for (int i = 0; i < 8; ++i) tail[tail_len - 1 - i] = uint8_t(bits >> (i * 8));
    for (size_t i = 0; i < tail_len; i += 64) block(tail + i);
    Sha256Hash out;
    for (int i = 0; i < 32; ++i) out[i] = uint8_t(h[i / 4] >> (24 - (i % 4) * 8));
    return out;
}

// ── .code decompression ─────────────────────────────────────────────────

static uint32_t U32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }
static uint64_t U64(const uint8_t* p) { return U32(p) | uint64_t(U32(p + 4)) << 32; }

bool DecompressCode(const std::vector<uint8_t>& in, std::vector<uint8_t>* out, std::string* err) {
    // Footer: u32 (header_len << 24 | compressed_len), u32 extra size. The stream is read from the end
    // backwards; bytes before the compressed region stay as they are.
    auto fail = [&](const char* m) { *err = std::string(".code: ") + m; return false; };
    if (in.size() < 8) return fail("too small");
    const uint32_t n = uint32_t(in.size());
    const uint32_t ends = U32(&in[n - 8]);
    const uint64_t dec_size = uint64_t(n) + U32(&in[n - 4]);
    const uint32_t header_len = ends >> 24, comp_len = ends & 0xFFFFFF;
    if (header_len < 8 || header_len > n || comp_len > n || comp_len < header_len) return fail("bad footer");
    if (dec_size > 0x10000000) return fail("decompressed size too large");
    std::vector<uint8_t>& d = *out;
    d.assign(size_t(dec_size), 0);
    std::memcpy(d.data(), in.data(), n);
    uint32_t index = n - header_len, stop = n - comp_len;
    uint64_t o = dec_size;
    while (index > stop) {
        uint8_t control = in[--index];
        for (int i = 0; i < 8 && index > stop; ++i, control <<= 1) {
            if (control & 0x80) {
                if (index - stop < 2) return fail("truncated reference");
                index -= 2;
                uint32_t v = in[index] | in[index + 1] << 8;
                uint32_t len = (v >> 12) + 3, dist = (v & 0xFFF) + 3;
                if (o < len) return fail("output underflow");
                for (uint32_t j = 0; j < len; ++j, --o) {
                    if (o - 1 + dist >= dec_size) return fail("reference out of range");
                    d[o - 1] = d[o - 1 + dist];
                }
            } else {
                if (o < 1) return fail("output underflow");
                d[--o] = in[--index];
            }
        }
    }
    return true;
}

// ── Cartridge ───────────────────────────────────────────────────────────

bool Cartridge::Read(uint64_t offset, void* dst, uint64_t size) {
    if (offset > file_size || size > file_size - offset) return false;
    f_.clear();
    f_.seekg(std::streamoff(offset));
    f_.read(static_cast<char*>(dst), std::streamsize(size));
    return bool(f_);
}

static std::string Str(const uint8_t* p, size_t n) {
    size_t len = 0;
    while (len < n && p[len]) ++len;
    return std::string(reinterpret_cast<const char*>(p), len);
}

static std::string Hex(uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%08X", v);
    return b;
}

static void ParseExHeader(const uint8_t* x, ExHeader* e) {
    e->name = Str(x, 8);
    e->flags = x[0xD];
    auto seg = [&](size_t o) { return CodeSegment{U32(x + o), U32(x + o + 4), U32(x + o + 8)}; };
    e->text = seg(0x10);
    e->stack_size = U32(x + 0x1C);
    e->ro = seg(0x20);
    e->data = seg(0x30);
    e->bss_size = U32(x + 0x3C);
    for (int i = 0; i < 48; ++i)
        if (uint64_t id = U64(x + 0x40 + i * 8)) e->dependencies.push_back(id);
    e->program_id = U64(x + 0x200);
    // 32 service slots at 0x250, then 2 extended slots (New 3DS) at 0x350.
    for (int i = 0; i < 34; ++i) {
        std::string s = Str(x + 0x250 + i * 8, 8);
        if (!s.empty()) e->services.push_back(s);
    }
    // ARM11 kernel capabilities: 28 descriptors at 0x370, kind given by the leading one bits.
    bool pending_range = false;  // map-range descriptors come in pairs (start, end)
    for (int i = 0; i < 28; ++i) {
        uint32_t c = U32(x + 0x370 + i * 4);
        if (c == 0xFFFFFFFF || c == 0) continue;
        e->kernel_caps.push_back(c);
        if ((c & 0xF8000000) == 0xF0000000) {          // 11110: system call mask
            uint32_t base = ((c >> 24) & 7) * 24;
            for (int b = 0; b < 24; ++b) if (c & (1u << b)) e->svcs.push_back(int(base + b));
        } else if ((c & 0xFE000000) == 0xFC000000) {   // 1111110: kernel release version
            e->kernel_version = c & 0xFFFF;
        } else if ((c & 0xFF000000) == 0xFE000000) {   // 11111110: handle table size
            e->handle_table_size = c & 0x7FFFF;
        } else if ((c & 0xFF800000) == 0xFF000000) {   // 111111110: kernel flags
            e->kernel_flags = c & 0x7FFFFF;
        } else if ((c & 0xFFE00000) == 0xFF800000) {   // 11111111100: map address range (start, end)
            std::string a = Hex((c & 0xFFFFF) << 12);
            if (pending_range) e->mappings.back() += "-" + a;
            else e->mappings.push_back(std::string((c & 0x100000) ? "range-ro " : "range ") + a);
            pending_range = !pending_range;
            continue;
        } else if ((c & 0xFFF00000) == 0xFFE00000) {   // 111111111110: map IO page
            e->mappings.push_back("io " + Hex((c & 0xFFFFF) << 12));
        } else if ((c & 0xF0000000) == 0xE0000000) {   // 1110: interrupt info
            e->mappings.push_back("interrupts " + Hex(c));
        } else {
            e->mappings.push_back("unknown " + Hex(c));
        }
        pending_range = false;
    }
    std::sort(e->svcs.begin(), e->svcs.end());
}

bool Cartridge::Open(const std::string& path, std::string* err) {
    f_.open(std::filesystem::u8path(path), std::ios::binary);
    if (!f_) { *err = path + ": cannot open"; return false; }
    f_.seekg(0, std::ios::end);
    file_size = uint64_t(f_.tellg());

    uint8_t h[0x200];
    if (!Read(0, h, sizeof h) || std::memcmp(h + 0x100, "NCSD", 4) != 0) {
        *err = "not a 3DS cartridge image (no NCSD header)";
        return false;
    }
    image_units = U32(h + 0x104);
    media_id = U64(h + 0x108);
    const uint64_t unit = 0x200ull << (h[0x18E] & 15);
    for (int i = 0; i < 8; ++i) {
        part_offset[i] = U32(h + 0x120 + i * 8) * unit;
        part_size[i] = U32(h + 0x124 + i * 8) * unit;
        if (part_size[i] && part_offset[i] + part_size[i] > file_size) {
            *err = "truncated image: partition " + std::to_string(i) + " ends at " +
                   std::to_string(part_offset[i] + part_size[i]) + " but the file has " + std::to_string(file_size) + " bytes";
            return false;
        }
    }
    if (!part_size[0]) { *err = "partition 0 (the game) is empty"; return false; }

    ncch_offset = part_offset[0];
    uint8_t n[0x200];
    if (!Read(ncch_offset, n, sizeof n) || std::memcmp(n + 0x100, "NCCH", 4) != 0) {
        *err = "partition 0 has no NCCH header";
        return false;
    }
    std::memcpy(ncch_flags, n + 0x188, 8);
    if (!(ncch_flags[7] & 0x4)) {
        *err = "this image is encrypted; decrypt it with your own console first";
        return false;
    }
    program_id = U64(n + 0x118);
    product_code = Str(n + 0x150, 16);
    const uint64_t cu = 0x200ull << (ncch_flags[6] & 15);

    const uint32_t exh_size = U32(n + 0x180);
    if (exh_size) {
        if (exh_size != 0x400) { *err = "unexpected exheader size " + std::to_string(exh_size); return false; }
        exheader_raw.resize(0x800);
        if (!Read(ncch_offset + 0x200, exheader_raw.data(), 0x800)) { *err = "truncated exheader"; return false; }
        exheader_hash_ok = Sha256(exheader_raw.data(), 0x400) == *reinterpret_cast<const Sha256Hash*>(n + 0x160);
        ParseExHeader(exheader_raw.data(), &exheader);
    }
    if (U32(n + 0x1A4) && !ParseExeFs(ncch_offset + U32(n + 0x1A0) * cu, err)) return false;
    if (U32(n + 0x1B4) && !(ncch_flags[7] & 0x2) &&
        !ParseRomFs(ncch_offset + U32(n + 0x1B0) * cu, U32(n + 0x1B4) * cu, err)) return false;
    return true;
}

bool Cartridge::ParseExeFs(uint64_t off, std::string* err) {
    uint8_t h[0x200];
    if (!Read(off, h, sizeof h)) { *err = "truncated ExeFS header"; return false; }
    for (int i = 0; i < 10; ++i) {
        ExeFsFile e;
        e.name = Str(h + i * 16, 8);
        if (e.name.empty()) continue;
        e.offset = off + 0x200 + U32(h + i * 16 + 8);
        e.size = U32(h + i * 16 + 12);
        std::memcpy(e.hash.data(), h + 0x200 - 0x20 * (i + 1), 32);  // hashes are stored in reverse order
        if (e.offset + e.size > file_size) { *err = "truncated image: ExeFS file " + e.name; return false; }
        exefs.push_back(e);
    }
    return true;
}

bool Cartridge::ReadExeFsFile(const std::string& name, std::vector<uint8_t>* out, std::string* err) {
    for (const ExeFsFile& e : exefs) {
        if (e.name != name) continue;
        out->resize(e.size);
        if (!Read(e.offset, out->data(), e.size)) { *err = "cannot read ExeFS " + name; return false; }
        if (Sha256(out->data(), e.size) != e.hash) { *err = "ExeFS " + name + ": SHA-256 mismatch"; return false; }
        return true;
    }
    *err = "no ExeFS file " + name;
    return false;
}

bool Cartridge::ReadCode(std::vector<uint8_t>* out, std::string* err) {
    std::vector<uint8_t> raw;
    if (!ReadExeFsFile(".code", &raw, err)) return false;
    if (!exheader.CodeCompressed()) *out = std::move(raw);
    else if (!DecompressCode(raw, out, err)) return false;
    // Layout as loaded: text and rodata in whole pages, then data; data may or may not be padded to its
    // pages (SMT IV USA: padded, so the size is exactly all pages).
    const ExHeader& x = exheader;
    const uint64_t min = (uint64_t(x.text.pages) + x.ro.pages) * 0x1000 + x.data.size;
    const uint64_t max = (uint64_t(x.text.pages) + x.ro.pages + x.data.pages) * 0x1000;
    if (out->size() < min || out->size() > max) {
        *err = ".code is " + std::to_string(out->size()) + " bytes, the code set expects " + std::to_string(min) +
               " to " + std::to_string(max);
        return false;
    }
    return true;
}

// ── RomFS ───────────────────────────────────────────────────────────────

static std::string Utf16Name(const uint8_t* p, uint32_t bytes) {
    std::string s;
    for (uint32_t i = 0; i + 1 < bytes; i += 2) {
        uint32_t c = p[i] | p[i + 1] << 8;
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < bytes) {
            uint32_t lo = p[i + 2] | p[i + 3] << 8;
            if (lo >= 0xDC00 && lo < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00); i += 2; }
        }
        if (c < 0x80) s += char(c);
        else if (c < 0x800) { s += char(0xC0 | c >> 6); s += char(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { s += char(0xE0 | c >> 12); s += char(0x80 | ((c >> 6) & 0x3F)); s += char(0x80 | (c & 0x3F)); }
        else { s += char(0xF0 | c >> 18); s += char(0x80 | ((c >> 12) & 0x3F)); s += char(0x80 | ((c >> 6) & 0x3F)); s += char(0x80 | (c & 0x3F)); }
    }
    return s;
}

bool Cartridge::ParseRomFs(uint64_t off, uint64_t size, std::string* err) {
    // IVFC header; level 3 (the file system) follows the master hash, aligned to its block size.
    uint8_t iv[0x60];
    if (!Read(off, iv, sizeof iv) || std::memcmp(iv, "IVFC", 4) != 0) { *err = "RomFS: no IVFC header"; return false; }
    const uint32_t master_hash = U32(iv + 0x08), l3_log2 = U32(iv + 0x4C);
    if (l3_log2 > 24) { *err = "RomFS: bad block size"; return false; }
    const uint64_t l3_block = 1ull << l3_log2;
    const uint64_t l3 = off + (0x60 + master_hash + l3_block - 1) / l3_block * l3_block;
    uint8_t h[0x28];
    if (l3 + sizeof h > off + size || !Read(l3, h, sizeof h) || U32(h) != 0x28) { *err = "RomFS: bad level 3 header"; return false; }
    romfs_level3 = l3;
    romfs_level3_size = off + size - l3;
    std::vector<uint8_t> dirs(U32(h + 0x10)), files(U32(h + 0x20));
    const uint64_t data = l3 + U32(h + 0x24);
    if (!Read(l3 + U32(h + 0x0C), dirs.data(), dirs.size()) || !Read(l3 + U32(h + 0x1C), files.data(), files.size())) {
        *err = "truncated image: RomFS tables";
        return false;
    }
    // Walk the tree; a visit budget stops cycles in a damaged table.
    size_t budget = dirs.size() / 0x18 + files.size() / 0x20 + 2;
    auto name = [&](const std::vector<uint8_t>& t, uint32_t at, uint32_t len_at, std::string* out) {
        uint32_t len = U32(&t[at + len_at]);
        if (len > t.size() - at - len_at - 4) return false;
        *out = Utf16Name(&t[at + len_at + 4], len);
        return *out != "." && *out != ".." && out->find_first_of("/\\:") == std::string::npos;
    };
    std::vector<std::pair<uint32_t, std::string>> stack{{0, ""}};
    while (!stack.empty()) {
        auto [d, prefix] = stack.back();
        stack.pop_back();
        if (budget-- == 0 || d > dirs.size() || dirs.size() - d < 0x18) { *err = "RomFS: bad directory table"; return false; }
        for (uint32_t c = U32(&dirs[d + 8]); c != 0xFFFFFFFF; c = U32(&dirs[c + 4])) {
            std::string n;
            if (budget-- == 0 || c > dirs.size() || dirs.size() - c < 0x18 || !name(dirs, c, 0x14, &n)) {
                *err = "RomFS: bad directory entry";
                return false;
            }
            stack.push_back({c, prefix + "/" + n});
        }
        for (uint32_t c = U32(&dirs[d + 12]); c != 0xFFFFFFFF; c = U32(&files[c + 4])) {
            std::string n;
            if (budget-- == 0 || c > files.size() || files.size() - c < 0x20 || !name(files, c, 0x1C, &n)) {
                *err = "RomFS: bad file entry";
                return false;
            }
            RomFsFile r{prefix + "/" + n, data + U64(&files[c + 8]), U64(&files[c + 16])};
            if (r.offset > off + size || r.size > off + size - r.offset) { *err = "RomFS: " + r.path + " is outside the RomFS"; return false; }
            romfs.push_back(r);
        }
    }
    return true;
}

bool Cartridge::ReadRomFsFile(const std::string& path, std::vector<uint8_t>* out, std::string* err) {
    for (const RomFsFile& r : romfs) {
        if (r.path != path) continue;
        out->resize(size_t(r.size));
        if (Read(r.offset, out->data(), r.size)) return true;
        *err = "cannot read " + path;
        return false;
    }
    *err = "no RomFS file " + path;
    return false;
}

} // namespace personarm::ctr
