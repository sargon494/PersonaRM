/* recomp.h for TinyCC (docs/CTR_RUNTIME.md): the interface between the recompiled game code and its
   runtime, ABI version 4, the same layout as 3dsrecomp's abi/recomp.h (MIT, Copyright (c) fearkov, see
   THIRD_PARTY_NOTICES.md), from which it is adapted. personarm_ctr prepare writes it over the generated
   one and compiles with libtcc, -nostdlib: no C library headers (stdint.h, string.h, math.h and time.h
   are this file too), plain loads and stores instead of small memcpy, the GCC built-ins TinyCC lacks.
   Embedded in personarm_ctr by src/CMakeLists.txt; part of the preparation's cache key. */
#ifndef RECOMP_H
#define RECOMP_H

typedef signed char int8_t;
typedef unsigned char uint8_t;
typedef short int16_t;
typedef unsigned short uint16_t;
typedef int int32_t;
typedef unsigned int uint32_t;
typedef long long int64_t;
typedef unsigned long long uint64_t;
typedef unsigned long long size_t;
#define INT32_MAX 0x7FFFFFFF
#define INT32_MIN (-INT32_MAX - 1)
#define NULL ((void *)0)
void *memcpy(void *, const void *, size_t);
void *memset(void *, int, size_t);
void *memmove(void *, const void *, size_t);
/* sqrtss / sqrtsd, from personarm_ctr's support code: correctly rounded, as the C library's */
float prm_sqrtf(float);
double prm_sqrt(double);
#define sqrtf prm_sqrtf
#define sqrt prm_sqrt
static inline double fabs(double v) { union { double d; uint64_t u; } x; x.d = v; x.u &= 0x7FFFFFFFFFFFFFFFull; return x.d; }
static inline uint32_t prm_bswap32(uint32_t v) { return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24); }
static inline int prm_clz(uint32_t v) { int n = 0; if (!v) return 32; while (!(v & 0x80000000u)) { v <<= 1; n++; } return n; }
#define __builtin_bswap32(x) prm_bswap32(x)
#define __builtin_clz(x) prm_clz(x)
/* the steady clocks the overrides read: GetTickCount64 from kernel32 (prepare links it), clock_gettime from
   the C library the runtime has loaded */
#ifdef _WIN32
#define __stdcall
#else
struct timespec { long tv_sec; long tv_nsec; };
#define CLOCK_MONOTONIC 1
int clock_gettime(int, struct timespec *);
#endif

#define RECOMP_ABI 4

typedef struct Context Context;
typedef void (*Code)(Context *);

typedef struct Host {
    uint8_t (*read8)(Context *, uint32_t);
    uint16_t (*read16)(Context *, uint32_t);
    uint32_t (*read32)(Context *, uint32_t);
    void (*write8)(Context *, uint32_t, uint8_t);
    void (*write16)(Context *, uint32_t, uint16_t);
    void (*write32)(Context *, uint32_t, uint32_t);
    void (*interpret)(Context *, uint32_t address, uint32_t opcode);
    Code (*lookup)(Context *, uint32_t address);
} Host;

enum { EXIT_NONE, EXIT_SVC, EXIT_BUDGET, EXIT_UNWIND };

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
    uint8_t *const *read_pages;
    uint8_t *const *write_pages;
    uint32_t *vfp;
    uint32_t *fpscr;
    const Host *host;
    void *user;
};

typedef struct Entry { uint32_t address; Code code; } Entry;
typedef struct Module { const char *name; uint32_t *base; uint32_t size; uint32_t count; const Entry *entries; } Module;
typedef struct Piece { uint32_t start; uint32_t end; uint64_t hash; } Piece;
typedef struct Run { uint32_t first; uint32_t end; } Run;
typedef struct Origin { uint32_t first; uint32_t count; uint32_t start; } Origin;
typedef struct Origins {
    uint32_t count;
    uint32_t piece_count;
    const Piece *pieces;
    const Origin *functions;
    const Run *runs;
    const uint32_t *owners;
    uint8_t *stale;
    uint32_t *starts;
} Origins;

#define NO_ORIGIN 0xFFFFFFFFu
#define NO_START 0xFFFFFFFFu

#ifdef _WIN32
#define RECOMP_EXPORT __declspec(dllexport)
#else
#define RECOMP_EXPORT
#endif
#define RECOMP_HIDDEN
#define LIKELY(x) (x)
#define UNLIKELY(x) (x)
#define ALWAYS_INLINE inline

#define READ_PAGES(c) ((c)->read_pages)
#define WRITE_PAGES(c) ((c)->write_pages)

/* x86-64 and ARM64 load and store unaligned words: no memcpy, which TinyCC would call. TinyCC inlines no
   function, so the page-table fast paths are macros (GNU statement expressions, which TinyCC has): a guest
   access is a few instructions, a call only when the page goes through the host. */
#define PRM_READ(c, pages, address, T, last, slow) ({ \
    uint32_t prm_a_ = (address); \
    uint8_t *prm_p_ = (pages)[prm_a_ >> 12]; \
    (prm_p_ && (prm_a_ & 0xFFF) <= (last)) ? *(const T *)(prm_p_ + (prm_a_ & 0xFFF)) : (c)->host->slow((c), prm_a_); })
#define PRM_WRITE(c, pages, address, value, T, last, slow) ({ \
    uint32_t prm_a_ = (address); \
    T prm_v_ = (T)(value); \
    uint8_t *prm_p_ = (pages)[prm_a_ >> 12]; \
    if (prm_p_ && (prm_a_ & 0xFFF) <= (last)) *(T *)(prm_p_ + (prm_a_ & 0xFFF)) = prm_v_; \
    else (c)->host->slow((c), prm_a_, prm_v_); \
    (void)0; })
#define mem_read8_in(c, pages, address) PRM_READ(c, pages, address, uint8_t, 0xFFFu, read8)
#define mem_read16_in(c, pages, address) PRM_READ(c, pages, address, uint16_t, 0xFFEu, read16)
#define mem_read32_in(c, pages, address) PRM_READ(c, pages, address, uint32_t, 0xFFCu, read32)
#define mem_write8_in(c, pages, address, value) PRM_WRITE(c, pages, address, value, uint8_t, 0xFFFu, write8)
#define mem_write16_in(c, pages, address, value) PRM_WRITE(c, pages, address, value, uint16_t, 0xFFEu, write16)
#define mem_write32_in(c, pages, address, value) PRM_WRITE(c, pages, address, value, uint32_t, 0xFFCu, write32)
#define mem_span_in(pages, address, bytes) ({ \
    uint32_t prm_a_ = (address), prm_n_ = (bytes); \
    uint8_t *prm_p_ = (pages)[prm_a_ >> 12]; \
    (prm_p_ && (prm_a_ & 0xFFF) <= 0x1000 - prm_n_) ? prm_p_ + (prm_a_ & 0xFFF) : (uint8_t *)0; })

/* the same with an address that has no side effects (prepare's PureAddresses picks them), read again where it is
   needed rather than kept in a variable, which TinyCC would store and load back */
#define PRM_READ_P(c, pages, a, T, last, slow) \
    (((pages)[(a) >> 12] && ((a) & 0xFFF) <= (last)) ? *(const T *)((pages)[(a) >> 12] + ((a) & 0xFFF)) : (c)->host->slow((c), (a)))
#define PRM_WRITE_P(c, pages, a, value, T, last, slow) \
    (((pages)[(a) >> 12] && ((a) & 0xFFF) <= (last)) ? (void)(*(T *)((pages)[(a) >> 12] + ((a) & 0xFFF)) = (T)(value)) \
                                                      : (c)->host->slow((c), (a), (T)(value)))
#define mem_read8_p(c, address) PRM_READ_P((c), READ_PAGES(c), address, uint8_t, 0xFFFu, read8)
#define mem_read16_p(c, address) PRM_READ_P((c), READ_PAGES(c), address, uint16_t, 0xFFEu, read16)
#define mem_read32_p(c, address) PRM_READ_P((c), READ_PAGES(c), address, uint32_t, 0xFFCu, read32)
#define mem_write8_p(c, address, value) PRM_WRITE_P((c), WRITE_PAGES(c), address, value, uint8_t, 0xFFFu, write8)
#define mem_write16_p(c, address, value) PRM_WRITE_P((c), WRITE_PAGES(c), address, value, uint16_t, 0xFFEu, write16)
#define mem_write32_p(c, address, value) PRM_WRITE_P((c), WRITE_PAGES(c), address, value, uint32_t, 0xFFCu, write32)

#define mem_read8(c, address) mem_read8_in((c), READ_PAGES(c), (address))
#define mem_read16(c, address) mem_read16_in((c), READ_PAGES(c), (address))
#define mem_read32(c, address) mem_read32_in((c), READ_PAGES(c), (address))
#define mem_write8(c, address, value) mem_write8_in((c), WRITE_PAGES(c), (address), (value))
#define mem_write16(c, address, value) mem_write16_in((c), WRITE_PAGES(c), (address), (value))
#define mem_write32(c, address, value) mem_write32_in((c), WRITE_PAGES(c), (address), (value))
#define mem_read_span(c, address, bytes) ((const uint8_t *)mem_span_in(READ_PAGES(c), (address), (bytes)))
#define mem_write_span(c, address, bytes) mem_span_in(WRITE_PAGES(c), (address), (bytes))

#define load32(at) (*(const uint32_t *)(at))
#define store32(at, value) ((void)(*(uint32_t *)(at) = (value)))

#define C_EQ (ctx->z)
#define C_NE (!ctx->z)
#define C_CS (ctx->c)
#define C_CC (!ctx->c)
#define C_MI (ctx->n)
#define C_PL (!ctx->n)
#define C_VS (ctx->v)
#define C_VC (!ctx->v)
#define C_HI (ctx->c && !ctx->z)
#define C_LS (!ctx->c || ctx->z)
#define C_GE (ctx->n == ctx->v)
#define C_LT (ctx->n != ctx->v)
#define C_GT (!ctx->z && ctx->n == ctx->v)
#define C_LE (ctx->z || ctx->n != ctx->v)

static inline uint32_t ror32(uint32_t value, uint32_t amount) {
    amount &= 31;
    return amount ? (value >> amount) | (value << (32 - amount)) : value;
}
static inline uint32_t saturate(Context *ctx, int64_t value) {
    if (value > INT32_MAX) { ctx->q = 1; return 0x7FFFFFFFu; }
    if (value < INT32_MIN) { ctx->q = 1; return 0x80000000u; }
    return (uint32_t)(int32_t)value;
}
static inline uint32_t accumulate(Context *ctx, int64_t value) {
    if (value != (int32_t)value) ctx->q = 1;
    return (uint32_t)value;
}
#define HALF(value, top) ((int64_t)(int16_t)((top) ? (value) >> 16 : (value)))
static inline int64_t saturate_signed(int64_t value, int bits, int *saturated) {
    int64_t max = ((int64_t)1 << (bits - 1)) - 1, min = -((int64_t)1 << (bits - 1));
    if (value > max) { *saturated = 1; return max; }
    if (value < min) { *saturated = 1; return min; }
    return value;
}
static inline int64_t saturate_unsigned(int64_t value, int bits, int *saturated) {
    int64_t max = bits >= 32 ? 0xFFFFFFFFll : ((int64_t)1 << bits) - 1;
    if (value > max) { *saturated = 1; return max; }
    if (value < 0) { *saturated = 1; return 0; }
    return value;
}
static inline uint32_t media_saturate(Context *ctx, int64_t value, int bits, int is_unsigned) {
    int saturated = 0;
    int64_t result = is_unsigned ? saturate_unsigned(value, bits, &saturated) : saturate_signed(value, bits, &saturated);
    if (saturated) ctx->q = 1;
    return (uint32_t)result;
}
static inline uint32_t media_saturate16(Context *ctx, uint32_t value, int bits, int is_unsigned) {
    int saturated = 0;
    uint32_t out = 0;
    for (int i = 0; i < 2; i++) {
        int64_t lane = (int16_t)(value >> (16 * i));
        int64_t result = is_unsigned ? saturate_unsigned(lane, bits, &saturated) : saturate_signed(lane, bits, &saturated);
        out |= ((uint32_t)result & 0xFFFF) << (16 * i);
    }
    if (saturated) ctx->q = 1;
    return out;
}
static inline uint32_t media_lane(uint32_t a, uint32_t b, int width, int sub, int is_signed, int saturating, int halving, int *ge) {
    uint32_t mask = width == 16 ? 0xFFFFu : 0xFFu;
    int32_t wide;
    if (is_signed) {
        int32_t x = width == 16 ? (int16_t)a : (int8_t)a, y = width == 16 ? (int16_t)b : (int8_t)b;
        wide = sub ? x - y : x + y;
        *ge = wide >= 0;
    } else {
        int32_t x = a & mask, y = b & mask;
        wide = sub ? x - y : x + y;
        *ge = sub ? wide >= 0 : wide > (int32_t)mask;
    }
    int unused = 0;
    int64_t value = wide;
    if (halving) value = wide >> 1;
    else if (saturating) value = is_signed ? saturate_signed(wide, width, &unused) : saturate_unsigned(wide, width, &unused);
    return (uint32_t)value & mask;
}
static inline uint32_t media_parallel_lanes(Context *ctx, int op1, int op2, uint32_t a, uint32_t b) {
    int is_signed = !(op1 & 4), saturating = (op1 & 3) == 2, halving = (op1 & 3) == 3;
    uint32_t result = 0;
    int ge = 0, g;
    if (op2 <= 3) {
        int cross = op2 == 1 || op2 == 2;
        uint32_t b_lo = cross ? b >> 16 : b & 0xFFFF, b_hi = cross ? b & 0xFFFF : b >> 16;
        result = media_lane(a & 0xFFFF, b_lo, 16, op2 == 1 || op2 == 3, is_signed, saturating, halving, &g);
        if (g) ge |= 3;
        result |= media_lane(a >> 16, b_hi, 16, op2 == 2 || op2 == 3, is_signed, saturating, halving, &g) << 16;
        if (g) ge |= 12;
    } else {
        for (int i = 0; i < 4; i++) {
            result |= media_lane(a >> (8 * i), b >> (8 * i), 8, op2 == 7, is_signed, saturating, halving, &g) << (8 * i);
            if (g) ge |= 1 << i;
        }
    }
    if (!saturating && !halving) ctx->ge = ge;
    return result;
}
/* the byte operations a movie decoder lives on, on all four bytes at once (TinyCC inlines nothing, and the lane
   by lane version above costs a dozen calls): unsigned add and subtract setting GE, their saturating and halving
   forms, and the signed subtract; the rest goes lane by lane */
#define MEDIA_H 0x80808080u
#define MEDIA_L 0x7F7F7F7Fu
static inline uint32_t media_ge_bits(uint32_t x) { return (x >> 7 & 1) | (x >> 14 & 2) | (x >> 21 & 4) | (x >> 28 & 8); }
static inline uint32_t media_parallel_fn(Context *ctx, int op1, int op2, uint32_t a, uint32_t b) {
    if (op2 == 4 && (op1 == 5 || op1 == 6)) {  /* uadd8, uqadd8 */
        uint32_t sum = ((a & MEDIA_L) + (b & MEDIA_L)) ^ ((a ^ b) & MEDIA_H);
        uint32_t carry = ((a & b) | ((a | b) & ~sum)) & MEDIA_H;
        if (op1 == 6) return sum | ((carry >> 7) * 0xFFu);
        ctx->ge = (uint8_t)media_ge_bits(carry);
        return sum;
    }
    if (op2 == 7 && (op1 == 5 || op1 == 6 || op1 == 1)) {  /* usub8, uqsub8, ssub8 */
        uint32_t diff = ((a | MEDIA_H) - (b & MEDIA_L)) ^ ((a ^ ~b) & MEDIA_H);
        uint32_t borrow = ((~a & b) | (~(a ^ b) & diff)) & MEDIA_H;
        if (op1 == 6) return diff & ~((borrow >> 7) * 0xFFu);
        if (op1 == 5) ctx->ge = (uint8_t)(media_ge_bits(~borrow & MEDIA_H));
        else ctx->ge = (uint8_t)(media_ge_bits(~(diff ^ ((a ^ b) & (a ^ diff))) & MEDIA_H));  /* the sign, overflow undone */
        return diff;
    }
    if (op2 == 4 && op1 == 7) return (a & b) + (((a ^ b) >> 1) & MEDIA_L);  /* uhadd8 */
    return media_parallel_lanes(ctx, op1, op2, a, b);
}
/* the generated code names the operation with constants, so these pick the word form while compiling (TinyCC
   leaves out the branch of a constant ?: not taken) instead of calling the function above, which tests them */
#define MEDIA_UHADD8(a, b) ({ uint32_t x_ = (a), y_ = (b); (x_ & y_) + (((x_ ^ y_) >> 1) & MEDIA_L); })
#define MEDIA_UQADD8(a, b) ({ uint32_t x_ = (a), y_ = (b), s_ = ((x_ & MEDIA_L) + (y_ & MEDIA_L)) ^ ((x_ ^ y_) & MEDIA_H); \
    s_ | (((((x_ & y_) | ((x_ | y_) & ~s_)) & MEDIA_H) >> 7) * 0xFFu); })
#define MEDIA_UQSUB8(a, b) ({ uint32_t x_ = (a), y_ = (b), d_ = ((x_ | MEDIA_H) - (y_ & MEDIA_L)) ^ ((x_ ^ ~y_) & MEDIA_H); \
    d_ & ~(((((~x_ & y_) | (~(x_ ^ y_) & d_)) & MEDIA_H) >> 7) * 0xFFu); })
#define media_parallel(c, op1, op2, a, b) \
    ((op2) == 4 && (op1) == 7 ? MEDIA_UHADD8(a, b) : (op2) == 4 && (op1) == 6 ? MEDIA_UQADD8(a, b) \
     : (op2) == 7 && (op1) == 6 ? MEDIA_UQSUB8(a, b) : media_parallel_fn((c), (op1), (op2), (a), (b)))
static const uint32_t media_ge_masks[16] = {
    0x00000000u, 0x000000FFu, 0x0000FF00u, 0x0000FFFFu, 0x00FF0000u, 0x00FF00FFu, 0x00FFFF00u, 0x00FFFFFFu,
    0xFF000000u, 0xFF0000FFu, 0xFF00FF00u, 0xFF00FFFFu, 0xFFFF0000u, 0xFFFF00FFu, 0xFFFFFF00u, 0xFFFFFFFFu,
};
#define media_select(c, a, b) ({ uint32_t m_ = media_ge_masks[(c)->ge & 15]; ((a) & m_) | ((b) & ~m_); })
static inline uint32_t add_halves(uint32_t a, uint32_t b) { return ((a + b) & 0xFFFF) | (((a >> 16) + (b >> 16)) << 16); }
static inline uint32_t media_usad8(uint32_t a, uint32_t b) {
    uint32_t sum = 0;
    for (int i = 0; i < 4; i++) {
        int32_t x = (a >> (8 * i)) & 0xFF, y = (b >> (8 * i)) & 0xFF;
        sum += (uint32_t)(x > y ? x - y : y - x);
    }
    return sum;
}
static inline uint32_t reverse_bits(uint32_t value) {
    value = ((value >> 1) & 0x55555555u) | ((value & 0x55555555u) << 1);
    value = ((value >> 2) & 0x33333333u) | ((value & 0x33333333u) << 2);
    value = ((value >> 4) & 0x0F0F0F0Fu) | ((value & 0x0F0F0F0Fu) << 4);
    return prm_bswap32(value);
}
static inline uint32_t shift_lsl(uint32_t value, uint32_t amount, uint8_t *carry) {
    amount &= 0xFF;
    if (amount == 0) return value;
    if (amount < 32) { *carry = (value >> (32 - amount)) & 1; return value << amount; }
    *carry = amount == 32 ? value & 1 : 0;
    return 0;
}
static inline uint32_t shift_lsr(uint32_t value, uint32_t amount, uint8_t *carry) {
    amount &= 0xFF;
    if (amount == 0) return value;
    if (amount < 32) { *carry = (value >> (amount - 1)) & 1; return value >> amount; }
    *carry = amount == 32 ? value >> 31 : 0;
    return 0;
}
static inline uint32_t shift_asr(uint32_t value, uint32_t amount, uint8_t *carry) {
    amount &= 0xFF;
    if (amount == 0) return value;
    if (amount < 32) { *carry = ((int32_t)value >> (amount - 1)) & 1; return (uint32_t)((int32_t)value >> amount); }
    *carry = value >> 31;
    return (uint32_t)((int32_t)value >> 31);
}
static inline uint32_t shift_ror(uint32_t value, uint32_t amount, uint8_t *carry) {
    amount &= 0xFF;
    if (amount == 0) return value;
    amount &= 31;
    if (amount == 0) { *carry = value >> 31; return value; }
    *carry = (value >> (amount - 1)) & 1;
    return ror32(value, amount);
}

#define FPSCR_FZ (1u << 24)
#define FPSCR_LEN (7u << 16)
#define FPSCR(c) (*(c)->fpscr)

/* macros for the same reason as the memory accesses: a VFP instruction reads and writes its registers here */
#define vfp_from_s(bits) ({ union { uint32_t u; float f; } prm_fs_; prm_fs_.u = (bits); prm_fs_.f; })
#define vfp_from_d(low, high) ({ \
    union { uint64_t u; double d; } prm_fd_; \
    prm_fd_.u = (uint32_t)(low) | (uint64_t)(uint32_t)(high) << 32; \
    prm_fd_.d; })
#define vfp_to_s_in(fpscr, value) ({ \
    union { float f; uint32_t u; } prm_ts_; \
    prm_ts_.f = (value); \
    if (((fpscr) & FPSCR_FZ) && !(prm_ts_.u & 0x7F800000u)) prm_ts_.u &= 0x80000000u; \
    prm_ts_.u; })
#define vfp_to_d_in(fpscr, value) ({ \
    union { double d; uint64_t u; } prm_td_; \
    prm_td_.d = (value); \
    if (((fpscr) & FPSCR_FZ) && !(prm_td_.u & 0x7FF0000000000000ull)) prm_td_.u &= 0x8000000000000000ull; \
    prm_td_.u; })
#define vfp_to_s(c, value) vfp_to_s_in(FPSCR(c), (value))
#define vfp_to_d(c, value) vfp_to_d_in(FPSCR(c), (value))
#define VFP_SET_D(low, high, value) do { \
    uint64_t bits_ = vfp_to_d(ctx, (value)); \
    low = (uint32_t)bits_; \
    high = (uint32_t)(bits_ >> 32); \
} while (0)

static ALWAYS_INLINE float vfp_s(Context *ctx, int r) { return vfp_from_s(ctx->vfp[r]); }
static ALWAYS_INLINE double vfp_d(Context *ctx, int d) { return vfp_from_d(ctx->vfp[2 * d], ctx->vfp[2 * d + 1]); }
static ALWAYS_INLINE void vfp_set_s(Context *ctx, int r, float value) { ctx->vfp[r] = vfp_to_s_in(*ctx->fpscr, value); }
static ALWAYS_INLINE void vfp_set_d(Context *ctx, int d, double value) {
    uint64_t bits = vfp_to_d_in(*ctx->fpscr, value);
    ctx->vfp[2 * d] = (uint32_t)bits;
    ctx->vfp[2 * d + 1] = (uint32_t)(bits >> 32);
}
static inline uint32_t vfp_compared(uint32_t fpscr, double a, double b) {
    uint32_t flags = (a != a || b != b) ? 0x3 : a == b ? 0x6 : a < b ? 0x8 : 0x2;
    return (fpscr & 0x0FFFFFFFu) | flags << 28;
}
#define vfp_compare(c, a, b) (FPSCR(c) = vfp_compared(FPSCR(c), (a), (b)))
static inline uint32_t vfp_to_s32(double value) {
    if (value != value) return 0;
    if (value >= 2147483647.0) return 0x7FFFFFFFu;
    if (value <= -2147483648.0) return 0x80000000u;
    return (uint32_t)(int32_t)value;
}
static inline uint32_t vfp_to_u32(double value) {
    if (value != value) return 0;
    if (value >= 4294967295.0) return 0xFFFFFFFFu;
    if (value <= 0.0) return 0;
    return (uint32_t)value;
}
static inline float vfp_apply_s(int op, float a, float b, float acc) {
    switch (op) {
    case 0: return acc + a * b;
    case 1: return acc - a * b;
    case 2: return -acc + a * b;
    case 3: return -acc - a * b;
    case 4: return a * b;
    case 5: return -(a * b);
    case 6: return a + b;
    case 7: return a - b;
    case 8: return a / b;
    default: return sqrtf(b);
    }
}
static inline double vfp_apply_d(int op, double a, double b, double acc) {
    switch (op) {
    case 0: return acc + a * b;
    case 1: return acc - a * b;
    case 2: return -acc + a * b;
    case 3: return -acc - a * b;
    case 4: return a * b;
    case 5: return -(a * b);
    case 6: return a + b;
    case 7: return a - b;
    case 8: return a / b;
    case 9: return b;
    case 10: return fabs(b);
    case 11: return -b;
    default: return sqrt(b);
    }
}
static inline int vfp_step(int reg, int bank, int i, int stride) { return (reg & ~(bank - 1)) | ((reg + i * stride) & (bank - 1)); }
static void vfp_vector(Context *ctx, int op, int wide, int d, int n, int m) {
    uint32_t fpscr = *ctx->fpscr;
    int length = ((fpscr >> 16) & 7) + 1;
    int stride = ((fpscr >> 20) & 3) == 3 ? 2 : 1;
    int bank = wide ? 4 : 8;
    for (int i = 0; i < length; i++) {
        int dd = vfp_step(d, bank, i, stride), nn = vfp_step(n, bank, i, stride);
        int mm = m < bank ? m : vfp_step(m, bank, i, stride);
        if (wide && op >= 9 && op <= 11) {
            uint32_t low = ctx->vfp[2 * (mm & 15)], high = ctx->vfp[2 * (mm & 15) + 1];
            ctx->vfp[2 * (dd & 15)] = low;
            ctx->vfp[2 * (dd & 15) + 1] = op == 9 ? high : op == 10 ? high & 0x7FFFFFFFu : high ^ 0x80000000u;
        } else if (wide) {
            vfp_set_d(ctx, dd & 15, vfp_apply_d(op, vfp_d(ctx, nn & 15), vfp_d(ctx, mm & 15), vfp_d(ctx, dd & 15)));
        } else if (op >= 9 && op <= 11) {
            uint32_t bits = ctx->vfp[mm];
            ctx->vfp[dd] = op == 9 ? bits : op == 10 ? bits & 0x7FFFFFFFu : bits ^ 0x80000000u;
        } else {
            vfp_set_s(ctx, dd, vfp_apply_s(op, vfp_s(ctx, nn), vfp_s(ctx, mm), vfp_s(ctx, dd)));
        }
    }
}

#define RECOMP_DEPTH_LIMIT 2048
#define SYNC_OUT() do { } while (0)
#define SYNC_IN() do { } while (0)
#define RETURN() do { SYNC_OUT(); return; } while (0)
#define VFP_VECTOR(c, ...) do { SYNC_OUT(); vfp_vector((c), __VA_ARGS__); SYNC_IN(); } while (0)
#define CALL(code) do { \
    SYNC_OUT(); \
    if (++ctx->depth > RECOMP_DEPTH_LIMIT) { ctx->depth--; ctx->exit = EXIT_UNWIND; return; } \
    code(ctx); \
    ctx->depth--; \
    if (ctx->exit) return; \
    SYNC_IN(); \
} while (0)
static inline void recomp_call(Context *ctx) {
    Code code = ctx->host->lookup(ctx, ctx->r[15] | ctx->thumb);
    if (code) code(ctx);
    else ctx->exit = EXIT_UNWIND;
}
#define RETURNED(address) \
    if (ctx->r[15] != (address) || ctx->thumb) { target = ctx->r[15]; goto dispatch; }
#define RETURNED_T(address) \
    if (ctx->r[15] != (address) || !ctx->thumb) { target = ctx->r[15]; goto dispatch; }
#define RETURN_TO(value) do { \
    uint32_t v_ = (value); \
    SYNC_OUT(); \
    ctx->thumb = v_ & 1; \
    ctx->r[15] = v_ & (ctx->thumb ? ~1u : ~3u); \
    return; \
} while (0)
#define RETURN_TO_A(value) do { \
    uint32_t v_ = (value); \
    SYNC_OUT(); \
    if (v_ & 1) { ctx->thumb = 1; ctx->r[15] = v_ & ~1u; } \
    else ctx->r[15] = v_ & ~3u; \
    return; \
} while (0)
#define RETURN_TO_T(value) do { \
    uint32_t v_ = (value); \
    SYNC_OUT(); \
    if (!(v_ & 1)) { ctx->thumb = 0; ctx->r[15] = v_ & ~3u; } \
    else ctx->r[15] = v_ & ~1u; \
    return; \
} while (0)
#define JUMP_TO(value) do { \
    uint32_t v_ = (value); \
    SYNC_OUT(); \
    ctx->thumb = v_ & 1; \
    target = v_ & (ctx->thumb ? ~1u : ~3u); \
    goto dispatch; \
} while (0)
#define BUDGET_LEFT ctx->budget
#define BUDGET(address, count) \
    if ((BUDGET_LEFT -= (count)) < 0) { \
        BUDGET_LEFT += (count); \
        SYNC_OUT(); \
        ctx->r[15] = (address); \
        ctx->exit = EXIT_BUDGET; \
        return; \
    }
#define BLOCK_TO(address, count, way) \
    if ((BUDGET_LEFT -= (count)) < 0) { \
        BUDGET_LEFT += (count); \
        resume = (address); \
        goto way; \
    }
#define BLOCK(address, count) BLOCK_TO(address, count, out_of_budget)
#define OUT_OF_BUDGET_AT(way) \
    way: \
    SYNC_OUT(); \
    ctx->r[15] = resume; \
    ctx->exit = EXIT_BUDGET; \
    return
#define OUT_OF_BUDGET() OUT_OF_BUDGET_AT(out_of_budget)
#define SVC(next, number) do { \
    SYNC_OUT(); \
    ctx->r[15] = (next); \
    ctx->svc = (number); \
    ctx->exit = EXIT_SVC; \
    return; \
} while (0)
#define INTERPRET(address, opcode) do { \
    SYNC_OUT(); \
    ctx->host->interpret(ctx, (address), (opcode)); \
    if (ctx->exit) return; \
    SYNC_IN(); \
} while (0)
#define STALE_CHECK(flag) \
    if (flag) { ctx->exit = EXIT_UNWIND; return; }
#define RECOMP_OVERRIDE(address) void override_##address(Context *ctx)
#define RECOMP_OVERRIDE_IN(module, offset) void override_##module##_##offset(Context *ctx)
#define RECOMP_ORIGINAL(address) original_##address
#define RECOMP_ORIGINAL_IN(module, offset) original_##module##_##offset

#endif
