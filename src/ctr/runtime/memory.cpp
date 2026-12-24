#include "ctr/runtime/memory.h"

#include <algorithm>
#include <cstring>

namespace personarm::ctr {

namespace {
constexpr uint32_t kSystemBytes = 32u << 20;
constexpr uint32_t kPages = kFcramSize / kPageSize;

// first page and page count of each region: the application's, the system's, then the base region at the top
void RegionPages(Region r, uint32_t* first, uint32_t* count) {
    const uint32_t app = kAppBytes / kPageSize, sys = kSystemBytes / kPageSize;
    if (r == Region::Application) { *first = 0; *count = app; }
    else if (r == Region::System) { *first = app; *count = sys; }
    else { *first = app + sys; *count = kPages - app - sys; }
}
} // namespace

Memory::Memory()
    : fcram_(kFcramSize), vram_(kVramSize), dsp_(kDspSize), axi_(kAxiSize),
      read_(1u << 20), write_(1u << 20), phys_(1u << 20), used_(kPages) {}

uint8_t* Memory::HostOf(uint32_t pa) {
    if (pa - kFcramPaddr < kFcramSize) return &fcram_[pa - kFcramPaddr];
    if (pa - kVramPaddr < kVramSize) return &vram_[pa - kVramPaddr];
    if (pa - kDspPaddr < kDspSize) return &dsp_[pa - kDspPaddr];
    if (pa - kAxiPaddr < kAxiSize) return &axi_[pa - kAxiPaddr];
    return nullptr;
}

void Memory::Map(uint32_t va, uint32_t pa, uint32_t size, bool writable) {
    for (uint32_t off = 0; off < size; off += kPageSize) {
        const uint32_t page = (va + off) >> 12;
        uint8_t* host = HostOf(pa + off);
        read_[page] = host;
        write_[page] = writable ? host : nullptr;
        phys_[page] = host ? pa + off : 0;
    }
}

void Memory::Unmap(uint32_t va, uint32_t size) {
    for (uint32_t off = 0; off < size; off += kPageSize) {
        const uint32_t page = (va + off) >> 12;
        read_[page] = write_[page] = nullptr;
        phys_[page] = 0;
    }
}

uint32_t Memory::PhysicalOf(uint32_t va) const {
    const uint32_t pa = phys_[va >> 12];
    return pa ? pa + (va & 0xFFF) : 0;
}

bool Memory::Allocate(Region region, uint32_t size, bool top, uint32_t* paddr) {
    const uint32_t need = (size + kPageSize - 1) / kPageSize;
    uint32_t first, count;
    RegionPages(region, &first, &count);
    if (need == 0) { *paddr = kFcramPaddr; return true; }
    uint32_t run = 0;
    for (uint32_t k = 0; k < count; ++k) {
        const uint32_t i = top ? first + count - 1 - k : first + k;
        run = used_[i] ? 0 : run + 1;
        if (run != need) continue;
        const uint32_t start = top ? i : i + 1 - need;
        std::fill(used_.begin() + start, used_.begin() + start + need, uint8_t(1));
        *paddr = kFcramPaddr + start * kPageSize;
        return true;
    }
    return false;
}

void Memory::Free(uint32_t pa, uint32_t size) {
    if (pa - kFcramPaddr >= kFcramSize) return;
    const uint32_t first = (pa - kFcramPaddr) / kPageSize, end = std::min(kPages, first + size / kPageSize);
    std::fill(used_.begin() + first, used_.begin() + end, uint8_t(0));
}

uint32_t Memory::RegionSize(Region r) const {
    uint32_t first, count;
    RegionPages(r, &first, &count);
    return count * kPageSize;
}

uint32_t Memory::RegionUsed(Region r) const {
    uint32_t first, count;
    RegionPages(r, &first, &count);
    return uint32_t(std::count(used_.begin() + first, used_.begin() + first + count, uint8_t(1))) * kPageSize;
}

bool Memory::Read(uint32_t va, void* dst, uint32_t size) const {
    auto* out = static_cast<uint8_t*>(dst);
    while (size) {
        const uint32_t off = va & 0xFFF, n = std::min(size, kPageSize - off);
        const uint8_t* page = read_[va >> 12];
        if (!page) { std::memset(out, 0, size); return false; }
        std::memcpy(out, page + off, n);
        out += n; va += n; size -= n;
    }
    return true;
}

bool Memory::Write(uint32_t va, const void* src, uint32_t size, bool force) {
    auto* in = static_cast<const uint8_t*>(src);
    while (size) {
        const uint32_t off = va & 0xFFF, n = std::min(size, kPageSize - off);
        uint8_t* page = force ? read_[va >> 12] : write_[va >> 12];
        if (!page) return false;
        std::memcpy(page + off, in, n);
        in += n; va += n; size -= n;
    }
    return true;
}

uint32_t Memory::Read32(uint32_t va) const {
    uint32_t v = 0;
    Read(va, &v, 4);
    return v;
}

void Memory::Write32(uint32_t va, uint32_t value) { Write(va, &value, 4, true); }

std::string Memory::ReadCString(uint32_t va, uint32_t max) const {
    std::string s;
    for (uint32_t i = 0; i < max; ++i) {
        char c = 0;
        if (!Read(va + i, &c, 1) || !c) break;
        s += c;
    }
    return s;
}

} // namespace personarm::ctr
