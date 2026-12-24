#pragma once

// The recompiled code's interface (src/ctr/recomp.h, ABI version 4) as C++ sees it. recomp.h itself is C for
// TinyCC and declares its own integer types, so it cannot be included here; these structs must keep its layout
// exactly (the static_asserts below hold the offsets the generated code uses).

#include <cstddef>
#include <cstdint>

namespace personarm::ctr {

constexpr uint32_t kRecompAbi = 4;

struct Context;
using Code = void (*)(Context*);

struct Host {
    uint8_t (*read8)(Context*, uint32_t);
    uint16_t (*read16)(Context*, uint32_t);
    uint32_t (*read32)(Context*, uint32_t);
    void (*write8)(Context*, uint32_t, uint8_t);
    void (*write16)(Context*, uint32_t, uint16_t);
    void (*write32)(Context*, uint32_t, uint32_t);
    void (*interpret)(Context*, uint32_t address, uint32_t opcode);
    Code (*lookup)(Context*, uint32_t address);
};

enum : uint32_t { EXIT_NONE, EXIT_SVC, EXIT_BUDGET, EXIT_UNWIND };

struct Context {
    uint32_t r[16];
    uint8_t n, z, c, v, q, thumb, ge;
    uint8_t exclusive;
    int32_t budget;
    uint32_t exit;
    uint32_t svc;
    uint32_t depth;
    uint32_t exclusive_address;
    uint32_t tls;
    uint8_t* const* read_pages;
    uint8_t* const* write_pages;
    uint32_t* vfp;
    uint32_t* fpscr;
    const Host* host;
    void* user;
};

struct Entry {
    uint32_t address;  // bit 0 set for Thumb
    Code code;
};

static_assert(offsetof(Context, n) == 64 && offsetof(Context, budget) == 72 && offsetof(Context, tls) == 92, "recomp.h layout");
static_assert(offsetof(Context, read_pages) == 96 && offsetof(Context, host) == 128 && sizeof(Context) == 144, "recomp.h layout");
static_assert(sizeof(Entry) == 16, "recomp.h layout");

} // namespace personarm::ctr
