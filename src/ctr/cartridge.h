#pragma once

// Nintendo 3DS cartridge image reader (.3ds / .cci: NCSD container). Step 0 of docs/CTR_ROADMAP.md.
// Reads the NCSD partition table, the NCCH of partition 0 (the game), its extended header, ExeFS
// (with SHA-256 checks), the compressed .code and the RomFS tree. Decrypted images only: an NCCH
// without the NoCrypto flag is refused. The image is read on demand, never loaded whole.
// Formats: 3dbrew.org (NCSD, NCCH, NCCH/Extended Header, ExeFS, RomFS).

#include <array>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace personarm::ctr {

using Sha256Hash = std::array<uint8_t, 32>;
Sha256Hash Sha256(const uint8_t* data, size_t size);

/// Decompresses ExeFS .code ("backward LZ77"; the last 8 bytes are the footer). False on bad input.
bool DecompressCode(const std::vector<uint8_t>& in, std::vector<uint8_t>* out, std::string* err);

struct CodeSegment {
    uint32_t address = 0;
    uint32_t pages = 0;   // 4 KiB pages reserved
    uint32_t size = 0;    // bytes
};

struct ExHeader {
    std::string name;     // process name, e.g. the game's short title
    uint8_t flags = 0;    // bit 0: .code is compressed
    uint64_t program_id = 0;
    CodeSegment text, ro, data;
    uint32_t stack_size = 0;
    uint32_t bss_size = 0;
    std::vector<uint64_t> dependencies;  // system modules the game needs
    std::vector<std::string> services;   // service names the game may open
    // ARM11 kernel capabilities, decoded (raw descriptors kept in kernel_caps).
    std::vector<uint32_t> kernel_caps;
    std::vector<int> svcs;               // allowed system calls
    uint32_t kernel_version = 0;         // major << 8 | minor
    uint32_t handle_table_size = 0;
    uint32_t kernel_flags = 0;
    std::vector<std::string> mappings;   // memory / IO mappings, as text
    bool CodeCompressed() const { return flags & 1; }
};

struct ExeFsFile {
    std::string name;
    uint64_t offset = 0;  // absolute, in the image
    uint32_t size = 0;
    Sha256Hash hash{};
};

struct RomFsFile {
    std::string path;     // "/dir/file", UTF-8
    uint64_t offset = 0;  // absolute, in the image
    uint64_t size = 0;
};

class Cartridge {
public:
    /// Opens the image and parses every header and table. False with a message in *err.
    bool Open(const std::string& path, std::string* err);

    /// Reads `size` bytes at absolute image offset `offset`.
    bool Read(uint64_t offset, void* dst, uint64_t size);

    /// Reads an ExeFS file and checks its SHA-256 against the ExeFS header.
    bool ReadExeFsFile(const std::string& name, std::vector<uint8_t>* out, std::string* err);
    /// ExeFS .code, decompressed if the exheader says so, size checked against the code set.
    bool ReadCode(std::vector<uint8_t>* out, std::string* err);
    /// Reads a RomFS file by path ("/a/b.bin").
    bool ReadRomFsFile(const std::string& path, std::vector<uint8_t>* out, std::string* err);

    uint64_t file_size = 0;
    uint64_t media_id = 0;
    uint32_t image_units = 0;              // image size from the NCSD header, in media units
    std::array<uint64_t, 8> part_offset{}, part_size{};  // bytes
    uint64_t ncch_offset = 0;
    uint64_t program_id = 0;
    std::string product_code;
    uint8_t ncch_flags[8] = {};
    bool exheader_hash_ok = false;
    std::vector<uint8_t> exheader_raw;     // 0x800 bytes as stored
    ExHeader exheader;
    std::vector<ExeFsFile> exefs;
    std::vector<RomFsFile> romfs;
    uint64_t romfs_level3 = 0, romfs_level3_size = 0;  // the RomFS from its level 3 header to its end, as fs reads it

private:
    bool ParseExeFs(uint64_t off, std::string* err);
    bool ParseRomFs(uint64_t off, uint64_t size, std::string* err);
    std::ifstream f_;
};

} // namespace personarm::ctr
