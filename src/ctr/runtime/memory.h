#pragma once

// The address space of a 3DS application (docs/CTR_RUNTIME.md, "Runtime layout"; memory map from 3dbrew.org,
// "Memory layout"): the physical memories (FCRAM, VRAM, DSP RAM, AXI WRAM with the config and shared pages), the
// pages of FCRAM handed out by region, and the two page tables the recompiled code reads and writes through
// (Context::read_pages / write_pages, one host pointer per 4 KiB page, null = through the host callbacks).

#include <cstdint>
#include <string>
#include <vector>

namespace personarm::ctr {

constexpr uint32_t kPageSize = 0x1000;
constexpr uint32_t kFcramPaddr = 0x20000000, kFcramSize = 0x08000000;  // Old 3DS: 128 MiB
constexpr uint32_t kVramPaddr = 0x18000000, kVramSize = 0x00600000, kVramVaddr = 0x1F000000;
constexpr uint32_t kDspPaddr = 0x1FF00000, kDspSize = 0x00080000, kDspVaddr = 0x1FF00000;
constexpr uint32_t kAxiPaddr = 0x1FF80000, kAxiSize = 0x00080000;
constexpr uint32_t kConfigVaddr = 0x1FF80000, kSharedPageVaddr = 0x1FF81000;
constexpr uint32_t kTlsVaddr = 0x1FF82000, kTlsSize = 0x200, kIpcOffset = 0x80, kStaticBuffersOffset = 0x180;
constexpr uint32_t kHeapVaddr = 0x08000000, kSharedMemoryVaddr = 0x10000000, kStackTop = 0x10000000;
constexpr uint32_t kLinearVaddr = 0x14000000, kLinearSize = 0x08000000;  // kernels before 2.44
constexpr uint32_t kNewLinearVaddr = 0x30000000;                          // 2.44 on (SMT IV: Apocalypse)
constexpr uint32_t kAppBytes = 64u << 20;                                 // memory mode 0

enum class Region { Application, System, Base };

class StateIo;

class Memory {
public:
    Memory();

    /// The host bytes behind a physical address, or null.
    uint8_t* HostOf(uint32_t paddr);
    /// Maps [va, va + size) to physical [pa, pa + size), page by page; read-only pages have no write pointer.
    void Map(uint32_t va, uint32_t pa, uint32_t size, bool writable);
    void Unmap(uint32_t va, uint32_t size);
    /// The physical address behind a virtual one, 0 when unmapped.
    uint32_t PhysicalOf(uint32_t va) const;
    bool IsMapped(uint32_t va) const { return phys_[va >> 12] != 0; }

    /// Pages of FCRAM from a region, the lowest free run or (top) the highest; false when there is no room.
    bool Allocate(Region region, uint32_t size, bool top, uint32_t* paddr);
    void Free(uint32_t paddr, uint32_t size);
    uint32_t RegionSize(Region region) const;
    uint32_t RegionUsed(Region region) const;

    /// Guest accesses through the page tables, crossing pages as needed; false at the first unmapped page (or,
    /// for writes, a read-only one unless `force`, the loader's and services' own writes to read-only pages).
    bool Read(uint32_t va, void* dst, uint32_t size) const;
    bool Write(uint32_t va, const void* src, uint32_t size, bool force = false);
    uint32_t Read32(uint32_t va) const;
    void Write32(uint32_t va, uint32_t value);
    std::string ReadCString(uint32_t va, uint32_t max) const;

    /// Save states (src/ctr/state.h): the memories, the pages handed out and the page tables.
    void Serialize(StateIo& io);

    uint8_t* const* read_pages() const { return read_.data(); }
    uint8_t* const* write_pages() const { return write_.data(); }

private:
    std::vector<uint8_t> fcram_, vram_, dsp_, axi_;
    std::vector<uint8_t*> read_, write_;  // 2^20 entries each, the page tables of the Context
    std::vector<uint32_t> phys_;          // physical address of each virtual page, 0 = unmapped
    std::vector<uint8_t> used_;           // one per FCRAM page
};

} // namespace personarm::ctr
