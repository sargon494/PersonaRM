// The PICA200 vertex shader, interpreted: 3dbrew.org, "GPU/Shader Instruction Set - Opcodes". Inputs v0-v15, temporaries
// r0-r15, float uniforms c0-c95, outputs o0-o15; the swizzle table holds each instruction's operand descriptor.
// Multiplication follows the PICA's rule that 0 * inf is 0. Geometry shader instructions (EMIT, SETEMIT) are not
// here: SMT IV's title screen draws without one.
//
// Each program is decoded once (ShaderProgram::Load, again only when its code or swizzles change): register numbers,
// swizzles, negations and write masks taken apart ahead of time, so running a vertex is a switch over small records
// and one register file (v, r, c and o in a row) instead of bit fields and copies per operand.

#include <cmath>
#include <cstring>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif

#include "ctr/gpu/pica.h"

namespace personarm::ctr::gpu {

namespace {
inline float Mul(float a, float b) {
    const float r = a * b;
    return r != r && a == a && b == b ? 0.0f : r;  // NaN only from 0 * inf
}

struct Frame { uint32_t end, ret, repeat, increment, start; };
// calls, ifs and loops nested: the console's stacks hold 4 calls, 4 loops and 8 ifs, so 16 is room enough; no heap
struct Stack {
    Frame f[16];
    int n = 0;
    bool empty() const { return n == 0; }
    Frame& back() { return f[n - 1]; }
    void pop_back() { --n; }
};

// a row of kShaderLanes lanes at a time, the same operations as the scalar ones (SSE's max and min are x > y ? x : y
// and x < y ? x : y, its comparisons and products IEEE's)
constexpr int L = kShaderLanes;
using Row = float[L];
#if defined(__SSE2__) || defined(_M_X64)
static_assert(L % 4 == 0);
template <class F> inline void Each(const float* a, const float* b, float* o, F f) {
    for (int l = 0; l < L; l += 4) _mm_storeu_ps(o + l, f(_mm_loadu_ps(a + l), _mm_loadu_ps(b + l)));
}
inline void MulRow(const float* a, const float* b, float* o) {
    Each(a, b, o, [](__m128 x, __m128 y) {
        const __m128 r = _mm_mul_ps(x, y);
        const __m128 zero = _mm_and_ps(_mm_cmpunord_ps(r, r), _mm_and_ps(_mm_cmpord_ps(x, x), _mm_cmpord_ps(y, y)));
        return _mm_andnot_ps(zero, r);
    });
}
inline void AddRow(const float* a, const float* b, float* o) { Each(a, b, o, [](__m128 x, __m128 y) { return _mm_add_ps(x, y); }); }
inline void MaxRow(const float* a, const float* b, float* o) { Each(a, b, o, [](__m128 x, __m128 y) { return _mm_max_ps(x, y); }); }
inline void MinRow(const float* a, const float* b, float* o) { Each(a, b, o, [](__m128 x, __m128 y) { return _mm_min_ps(x, y); }); }
inline void GeRow(const float* a, const float* b, float* o) { Each(a, b, o, [](__m128 x, __m128 y) { return _mm_and_ps(_mm_cmpge_ps(x, y), _mm_set1_ps(1)); }); }
inline void LtRow(const float* a, const float* b, float* o) { Each(a, b, o, [](__m128 x, __m128 y) { return _mm_and_ps(_mm_cmplt_ps(x, y), _mm_set1_ps(1)); }); }
#else
inline void MulRow(const float* a, const float* b, float* o) { for (int l = 0; l < L; ++l) o[l] = Mul(a[l], b[l]); }
inline void AddRow(const float* a, const float* b, float* o) { for (int l = 0; l < L; ++l) o[l] = a[l] + b[l]; }
inline void MaxRow(const float* a, const float* b, float* o) { for (int l = 0; l < L; ++l) o[l] = a[l] > b[l] ? a[l] : b[l]; }
inline void MinRow(const float* a, const float* b, float* o) { for (int l = 0; l < L; ++l) o[l] = a[l] < b[l] ? a[l] : b[l]; }
inline void GeRow(const float* a, const float* b, float* o) { for (int l = 0; l < L; ++l) o[l] = a[l] >= b[l] ? 1.0f : 0.0f; }
inline void LtRow(const float* a, const float* b, float* o) { for (int l = 0; l < L; ++l) o[l] = a[l] < b[l] ? 1.0f : 0.0f; }
#endif

// decoded kinds beyond the opcodes themselves (which are below 0x40)
constexpr uint8_t kMad = 0x40, kBad = 0x41;
const float kOnes[4] = {1, 1, 1, 1};  // a uniform read outside c0-c95
} // namespace

void ShaderProgram::Load(const ShaderUnit& s) {
    if (valid_ && !std::memcmp(code_, s.code, sizeof code_) && !std::memcmp(swizzle_, s.swizzle, sizeof swizzle_)) return;
    std::memcpy(code_, s.code, sizeof code_);
    std::memcpy(swizzle_, s.swizzle, sizeof swizzle_);
    valid_ = true;
    for (int pc = 0; pc < 512; ++pc) {
        const uint32_t w = code_[pc], op = w >> 26;
        Op& o = ops_[pc];
        o = Op{};
        o.w = w;
        o.kind = uint8_t(op);
        if (op >= 0x20 && op < 0x2E) continue;  // flow control: read from the word as it runs
        uint32_t desc, dest, src[3] = {0, 0, 0};
        int rel;  // the source taking the address register's offset (the one with 7 bits)
        if (op >= 0x30) {  // MAD / MADI: src1 5 bits, the 7-bit source takes the offset
            const bool inverted = op < 0x38;
            desc = swizzle_[w & 0x1F];
            dest = w >> 24 & 0x1F;
            src[0] = w >> 17 & 0x1F;
            src[1] = inverted ? w >> 12 & 0x1F : w >> 10 & 0x7F;
            src[2] = inverted ? w >> 5 & 0x7F : w >> 5 & 0x1F;
            rel = inverted ? 2 : 1;
            o.idx = uint8_t(w >> 22 & 3);
            o.kind = kMad;
        } else {
            const bool inverted = op >= 0x18 && op <= 0x1B;
            desc = swizzle_[w & 0x7F];
            dest = w >> 21 & 0x1F;
            src[0] = inverted ? w >> 14 & 0x1F : w >> 12 & 0x7F;
            src[1] = inverted ? w >> 7 & 0x7F : w >> 7 & 0x1F;
            rel = inverted ? 1 : 0;
            o.idx = uint8_t(w >> 19 & 3);
            switch (op) {
            case 0x18: o.kind = 0x03; break;  // DPHI, DSTI, SGEI, SLTI: the same once decoded
            case 0x19: o.kind = 0x04; break;
            case 0x1A: o.kind = 0x09; break;
            case 0x1B: o.kind = 0x0A; break;
            case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x08: case 0x09:
            case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x0E: case 0x0F: case 0x12: case 0x13: case 0x2E: case 0x2F: break;
            default: o.kind = kBad;  // LITP and the reserved ones
            }
        }
        o.dest = uint8_t(dest < 0x10 ? kShaderOut + dest : dest);
        o.mask = uint8_t(desc & 0xF);
        // only a uniform source is moved by the offset
        o.rel = uint8_t(o.idx && src[rel] >= 0x20 ? rel : 3);
        for (int k = 0; k < 3; ++k) {
            const uint32_t base = 4 + uint32_t(k) * 9;  // src1 at bit 4, src2 at 13, src3 at 22
            const uint32_t sel = desc >> (base + 1) & 0xFF;
            o.src[k] = uint8_t(src[k]);
            o.neg[k] = desc >> base & 1;
            for (int c = 0; c < 4; ++c) o.sel[k][c] = uint8_t(sel >> (2 * (3 - c)) & 3);
        }
    }
}

bool ShaderProgram::Run(const ShaderUnit& s, uint32_t entry, float (*r)[4]) const {
    int a0[2] = {0, 0}, al = 0;
    bool cmp[2] = {false, false};
    Stack stack;
    uint32_t pc = entry & 511;

    auto condition = [&](uint32_t w) {
        const bool rx = w >> 25 & 1, ry = w >> 24 & 1;
        switch (w >> 22 & 3) {
        case 0: return (cmp[0] == rx) || (cmp[1] == ry);
        case 1: return (cmp[0] == rx) && (cmp[1] == ry);
        case 2: return cmp[0] == rx;
        default: return cmp[1] == ry;
        }
    };
    bool overflow = false;
    auto call = [&](uint32_t start, uint32_t count, uint32_t ret, uint32_t repeat, uint32_t increment) {
        if (stack.n == 16) { overflow = true; return; }
        stack.f[stack.n++] = {(start + count) & 511, ret & 511, repeat, increment, start & 511};
        pc = (start - 1) & 511;  // the loop's ++ lands on start
    };

    for (int steps = 0; steps < 1 << 20; ++steps) {
        while (!stack.empty() && pc == stack.back().end) {
            Frame& f = stack.back();
            al = int(uint8_t(al + int(f.increment)));
            if (f.repeat-- == 0) { pc = f.ret; stack.pop_back(); }
            else pc = f.start;
        }
        const Op& o = ops_[pc];
        // a source through its swizzle and negation
        auto operand = [&](int k, float* v) {
            const float* p;
            if (k == o.rel) {
                const int i = int(o.src[k]) - 0x20 + (o.idx == 1 ? a0[0] : o.idx == 2 ? a0[1] : al);
                p = i >= 0 && i < 96 ? r[0x20 + i] : kOnes;
            } else {
                p = r[o.src[k]];
            }
            const uint8_t* sel = o.sel[k];
            if (o.neg[k]) for (int c = 0; c < 4; ++c) v[c] = -p[sel[c]];
            else for (int c = 0; c < 4; ++c) v[c] = p[sel[c]];
        };
        auto write = [&](const float* v) {
            float* d = r[o.dest];
            if (o.mask == 0xF) { std::memcpy(d, v, 16); return; }
            for (int c = 0; c < 4; ++c)
                if (o.mask & (8u >> c)) d[c] = v[c];
        };
        float x[4], y[4], z[4], t[4];
        auto all = [&](float v) { t[0] = t[1] = t[2] = t[3] = v; };
        const uint32_t w = o.w;
        switch (o.kind) {
        case kMad:
            operand(0, x); operand(1, y); operand(2, z);
            for (int c = 0; c < 4; ++c) t[c] = Mul(x[c], y[c]) + z[c];
            write(t);
            pc = (pc + 1) & 511;
            continue;
        case 0x00: operand(0, x); operand(1, y); for (int c = 0; c < 4; ++c) t[c] = x[c] + y[c]; break;           // ADD
        case 0x01: operand(0, x); operand(1, y); all(Mul(x[0], y[0]) + Mul(x[1], y[1]) + Mul(x[2], y[2])); break;  // DP3
        case 0x02: operand(0, x); operand(1, y); all(Mul(x[0], y[0]) + Mul(x[1], y[1]) + Mul(x[2], y[2]) + Mul(x[3], y[3])); break;  // DP4
        case 0x03: operand(0, x); operand(1, y); all(Mul(x[0], y[0]) + Mul(x[1], y[1]) + Mul(x[2], y[2]) + y[3]); break;  // DPH(I)
        case 0x04: operand(0, x); operand(1, y); t[0] = 1; t[1] = Mul(x[1], y[1]); t[2] = x[2]; t[3] = y[3]; break;      // DST(I)
        case 0x05: operand(0, x); all(std::exp2(x[0])); break;                                                // EX2
        case 0x06: operand(0, x); all(std::log2(x[0])); break;                                                // LG2
        case 0x08: operand(0, x); operand(1, y); for (int c = 0; c < 4; ++c) t[c] = Mul(x[c], y[c]); break;    // MUL
        case 0x09: operand(0, x); operand(1, y); for (int c = 0; c < 4; ++c) t[c] = x[c] >= y[c] ? 1.0f : 0.0f; break;  // SGE(I)
        case 0x0A: operand(0, x); operand(1, y); for (int c = 0; c < 4; ++c) t[c] = x[c] < y[c] ? 1.0f : 0.0f; break;   // SLT(I)
        case 0x0B: operand(0, x); for (int c = 0; c < 4; ++c) t[c] = std::floor(x[c]); break;                 // FLR
        case 0x0C: operand(0, x); operand(1, y); for (int c = 0; c < 4; ++c) t[c] = x[c] > y[c] ? x[c] : y[c]; break;  // MAX
        case 0x0D: operand(0, x); operand(1, y); for (int c = 0; c < 4; ++c) t[c] = x[c] < y[c] ? x[c] : y[c]; break;  // MIN
        case 0x0E: operand(0, x); all(1.0f / x[0]); break;                                                    // RCP
        case 0x0F: operand(0, x); all(1.0f / std::sqrt(x[0])); break;                                         // RSQ
        case 0x12:                                                                                            // MOVA
            operand(0, x);
            if (o.mask & 8) a0[0] = int(x[0]);
            if (o.mask & 4) a0[1] = int(x[1]);
            pc = (pc + 1) & 511;
            continue;
        case 0x13: operand(0, t); break;                                                                      // MOV
        case 0x2E: case 0x2F: {                                                                               // CMP
            operand(0, x); operand(1, y);
            for (int c = 0; c < 2; ++c) {
                const uint32_t f = c == 0 ? w >> 24 & 7 : w >> 21 & 7;
                const float p = x[c], q = y[c];
                cmp[c] = f == 0 ? p == q : f == 1 ? p != q : f == 2 ? p < q : f == 3 ? p <= q : f == 4 ? p > q : f == 5 ? p >= q : true;
            }
            pc = (pc + 1) & 511;
            continue;
        }
        case kBad: return false;

        // flow control
        case 0x20: return false;  // BREAK outside a loop
        case 0x21: break;          // NOP
        case 0x22: return true;    // END
        case 0x23:                 // BREAKC
            if (condition(w)) {
                while (!stack.empty() && stack.back().repeat == 0 && stack.back().increment == 0) stack.pop_back();
                if (stack.empty()) return true;
                pc = stack.back().end;
                stack.pop_back();
                continue;
            }
            break;
        case 0x24: case 0x25: case 0x26: case 0x27: case 0x28: case 0x29: case 0x2C: case 0x2D: {
            const uint32_t dest = w >> 10 & 0xFFF, num = w & 0xFF;
            switch (o.kind) {
            case 0x24: call(dest, num, pc + 1, 0, 0); break;                                    // CALL
            case 0x25: if (condition(w)) call(dest, num, pc + 1, 0, 0); break;                  // CALLC
            case 0x26: if (s.b >> (w >> 22 & 0xF) & 1) call(dest, num, pc + 1, 0, 0); break;    // CALLU
            case 0x27: case 0x28: {                                                             // IFU / IFC
                const bool yes = o.kind == 0x27 ? (s.b >> (w >> 22 & 0xF) & 1) != 0 : condition(w);
                if (yes) call(pc + 1, dest - pc - 1, dest + num, 0, 0);
                else call(dest, num, dest + num, 0, 0);
                break;
            }
            case 0x29: {  // LOOP over int uniform i: x times + 1, aL from y by z
                const uint8_t* i = s.i[w >> 22 & 3];
                al = i[1];
                call(pc + 1, dest - pc, dest + 1, i[0], i[2]);
                break;
            }
            case 0x2C: if (condition(w)) pc = (dest - 1) & 511; break;                                       // JMPC
            default: if (((s.b >> (w >> 22 & 0xF)) & 1) == !(num & 1)) pc = (dest - 1) & 511; break;       // JMPU
            }
            if (overflow) return false;
            pc = (pc + 1) & 511;
            continue;
        }
        case 0x2A: case 0x2B: break;  // EMIT / SETEMIT: geometry shaders only
        default: return false;
        }
        if (o.kind < 0x20) write(t);
        pc = (pc + 1) & 511;
    }
    return false;
}

// Several vertices at once (ShaderBatch: each register component a row of lanes), so one decoded instruction does
// the work of kShaderLanes. Flow control that depends only on uniforms (CALL, CALLU, IFU, JMPU, LOOP) is the same for
// every lane; IFC and CALLC whose condition differs between lanes run each side with the lanes that take it (writes
// masked), as a GPU would. What would need lanes to part ways for good (a JMPC or BREAKC that differs, END or a LOOP
// in a masked region, anything that fails) returns false, and the caller runs those vertices one by one with Run:
// a shader has no side effects, so starting over gives the same result.
bool ShaderProgram::RunBatch(const ShaderUnit& s, uint32_t entry, ShaderBatch& b) const {
    constexpr uint32_t kAll = (1u << L) - 1;
    float (&r)[kShaderRegs][4][L] = b.r;
    int a0[2][L] = {}, al = 0;
    bool cmp[2][L] = {};
    struct BatchFrame { uint32_t end, ret, repeat, increment, start, restore, else_mask, else_start, else_end; };
    BatchFrame stack[16];
    int n = 0;
    uint32_t exec = kAll;
    uint32_t pc = entry & 511;

    auto condition = [&](uint32_t w) {  // the lanes for which it holds
        const bool rx = w >> 25 & 1, ry = w >> 24 & 1;
        const uint32_t mode = w >> 22 & 3;
        uint32_t m = 0;
        for (int l = 0; l < L; ++l) {
            const bool x = cmp[0][l] == rx, y = cmp[1][l] == ry;
            const bool c = mode == 0 ? x || y : mode == 1 ? x && y : mode == 2 ? x : y;
            m |= uint32_t(c) << l;
        }
        return m & exec;
    };
    auto push = [&](uint32_t start, uint32_t count, uint32_t ret, uint32_t repeat, uint32_t increment) {
        if (n == 16) return false;
        stack[n++] = {(start + count) & 511, ret & 511, repeat, increment, start & 511, exec, 0, 0, 0};
        pc = (start - 1) & 511;  // the loop's ++ lands on start
        return true;
    };

    for (int steps = 0; steps < 1 << 20; ++steps) {
        while (n && pc == stack[n - 1].end) {
            BatchFrame& f = stack[n - 1];
            if (f.else_mask) {  // a divided IFC: its other side, for the other lanes
                exec = f.else_mask;
                f.else_mask = 0;
                pc = f.else_start;
                f.end = f.else_end;
                continue;
            }
            al = int(uint8_t(al + int(f.increment)));
            if (f.repeat-- == 0) { pc = f.ret; exec = f.restore; --n; }
            else pc = f.start;
        }
        const Op& o = ops_[pc];
        Row x[4], y[4], z[4], t[4];
        auto operand = [&](int k, Row* v) {
            if (k == o.rel) {
                int i[L];
                for (int l = 0; l < L; ++l) i[l] = int(o.src[k]) - 0x20 + (o.idx == 1 ? a0[0][l] : o.idx == 2 ? a0[1][l] : al);
                for (int c = 0; c < 4; ++c)
                    for (int l = 0; l < L; ++l) v[c][l] = i[l] >= 0 && i[l] < 96 ? s.f[i[l]][o.sel[k][c]] : 1.0f;
            } else {
                for (int c = 0; c < 4; ++c) std::memcpy(v[c], r[o.src[k]][o.sel[k][c]], sizeof(Row));
            }
            if (o.neg[k])
                for (int c = 0; c < 4; ++c)
                    for (int l = 0; l < L; ++l) v[c][l] = -v[c][l];
        };
        auto write = [&](Row* v) {
            auto& d = r[o.dest];
            for (int c = 0; c < 4; ++c) {
                if (!(o.mask & (8u >> c))) continue;
                if (exec == kAll) std::memcpy(d[c], v[c], sizeof(Row));
                else
                    for (int l = 0; l < L; ++l)
                        if (exec >> l & 1) d[c][l] = v[c][l];
            }
        };
        auto all = [&](const Row& v) { for (int c = 0; c < 4; ++c) std::memcpy(t[c], v, sizeof(Row)); };
        Row u;
        const uint32_t w = o.w;
        switch (o.kind) {
        case kMad:
            operand(0, x); operand(1, y); operand(2, z);
            for (int c = 0; c < 4; ++c) { MulRow(x[c], y[c], t[c]); AddRow(t[c], z[c], t[c]); }
            break;
        case 0x00: operand(0, x); operand(1, y); for (int c = 0; c < 4; ++c) AddRow(x[c], y[c], t[c]); break;  // ADD
        case 0x01: case 0x02: case 0x03: {  // DP3, DP4, DPH(I): summed left to right, as one by one
            operand(0, x); operand(1, y);
            Row m;
            MulRow(x[0], y[0], u);
            for (int c = 1; c < 3; ++c) { MulRow(x[c], y[c], m); AddRow(u, m, u); }
            if (o.kind == 0x02) { MulRow(x[3], y[3], m); AddRow(u, m, u); }
            else if (o.kind == 0x03) AddRow(u, y[3], u);
            all(u);
            break;
        }
        case 0x04:  // DST(I)
            operand(0, x); operand(1, y);
            for (int l = 0; l < L; ++l) { t[0][l] = 1; t[1][l] = Mul(x[1][l], y[1][l]); t[2][l] = x[2][l]; t[3][l] = y[3][l]; }
            break;
        case 0x05: operand(0, x); for (int l = 0; l < L; ++l) u[l] = std::exp2(x[0][l]); all(u); break;            // EX2
        case 0x06: operand(0, x); for (int l = 0; l < L; ++l) u[l] = std::log2(x[0][l]); all(u); break;            // LG2
        case 0x08: operand(0, x); operand(1, y); for (int c = 0; c < 4; ++c) MulRow(x[c], y[c], t[c]); break;  // MUL
        case 0x09: operand(0, x); operand(1, y); for (int c = 0; c < 4; ++c) GeRow(x[c], y[c], t[c]); break;   // SGE(I)
        case 0x0A: operand(0, x); operand(1, y); for (int c = 0; c < 4; ++c) LtRow(x[c], y[c], t[c]); break;   // SLT(I)
        case 0x0B: operand(0, x); for (int c = 0; c < 4; ++c) for (int l = 0; l < L; ++l) t[c][l] = std::floor(x[c][l]); break;  // FLR
        case 0x0C: operand(0, x); operand(1, y); for (int c = 0; c < 4; ++c) MaxRow(x[c], y[c], t[c]); break;  // MAX
        case 0x0D: operand(0, x); operand(1, y); for (int c = 0; c < 4; ++c) MinRow(x[c], y[c], t[c]); break;  // MIN
        case 0x0E: operand(0, x); for (int l = 0; l < L; ++l) u[l] = 1.0f / x[0][l]; all(u); break;                // RCP
        case 0x0F: operand(0, x); for (int l = 0; l < L; ++l) u[l] = 1.0f / std::sqrt(x[0][l]); all(u); break;     // RSQ
        case 0x12:                                                                                                  // MOVA
            operand(0, x);
            for (int l = 0; l < L; ++l) {
                if (!(exec >> l & 1)) continue;
                if (o.mask & 8) a0[0][l] = int(x[0][l]);
                if (o.mask & 4) a0[1][l] = int(x[1][l]);
            }
            pc = (pc + 1) & 511;
            continue;
        case 0x13: operand(0, t); break;  // MOV
        case 0x2E: case 0x2F: {           // CMP
            operand(0, x); operand(1, y);
            for (int c = 0; c < 2; ++c) {
                const uint32_t f = c == 0 ? w >> 24 & 7 : w >> 21 & 7;
                for (int l = 0; l < L; ++l) {
                    if (!(exec >> l & 1)) continue;
                    const float p = x[c][l], q = y[c][l];
                    cmp[c][l] = f == 0 ? p == q : f == 1 ? p != q : f == 2 ? p < q : f == 3 ? p <= q : f == 4 ? p > q : f == 5 ? p >= q : true;
                }
            }
            pc = (pc + 1) & 511;
            continue;
        }

        // flow control
        case 0x21: case 0x2A: case 0x2B: pc = (pc + 1) & 511; continue;  // NOP; EMIT, SETEMIT (geometry shaders only)
        case 0x22: return exec == kAll;                                   // END
        case 0x23: {                                                      // BREAKC
            const uint32_t c = condition(w);
            if (!c) { pc = (pc + 1) & 511; continue; }
            if (c != exec || exec != kAll) return false;
            while (n && stack[n - 1].repeat == 0 && stack[n - 1].increment == 0) --n;
            if (!n) return true;
            pc = stack[--n].end;
            continue;
        }
        case 0x24: case 0x25: case 0x26: case 0x27: case 0x28: case 0x29: case 0x2C: case 0x2D: {
            const uint32_t dest = w >> 10 & 0xFFF, num = w & 0xFF;
            bool ok = true;
            switch (o.kind) {
            case 0x24: ok = push(dest, num, pc + 1, 0, 0); break;                                   // CALL
            case 0x25: {                                                                            // CALLC
                const uint32_t c = condition(w);
                if (!c) break;
                const uint32_t outer = exec;
                exec = c;
                ok = push(dest, num, pc + 1, 0, 0);
                if (ok) stack[n - 1].restore = outer;
                break;
            }
            case 0x26: if (s.b >> (w >> 22 & 0xF) & 1) ok = push(dest, num, pc + 1, 0, 0); break;  // CALLU
            case 0x27:                                                                              // IFU
                if (s.b >> (w >> 22 & 0xF) & 1) ok = push(pc + 1, dest - pc - 1, dest + num, 0, 0);
                else ok = push(dest, num, dest + num, 0, 0);
                break;
            case 0x28: {                                                                            // IFC
                const uint32_t c = condition(w);
                if (c == exec) ok = push(pc + 1, dest - pc - 1, dest + num, 0, 0);
                else if (!c) ok = push(dest, num, dest + num, 0, 0);
                else {
                    const uint32_t outer = exec;
                    exec = c;
                    ok = push(pc + 1, dest - pc - 1, dest + num, 0, 0);
                    if (ok) {
                        BatchFrame& f = stack[n - 1];
                        f.restore = outer;
                        f.else_mask = outer & ~c;
                        f.else_start = dest & 511;
                        f.else_end = (dest + num) & 511;
                    }
                }
                break;
            }
            case 0x29: {  // LOOP: aL is one for all lanes, so not in a divided region
                if (exec != kAll) return false;
                const uint8_t* i = s.i[w >> 22 & 3];
                al = i[1];
                ok = push(pc + 1, dest - pc, dest + 1, i[0], i[2]);
                break;
            }
            case 0x2C: {  // JMPC
                const uint32_t c = condition(w);
                if (c && c != exec) return false;
                if (c) pc = (dest - 1) & 511;
                break;
            }
            default: if (((s.b >> (w >> 22 & 0xF)) & 1) == !(num & 1)) pc = (dest - 1) & 511; break;  // JMPU
            }
            if (!ok) return false;
            pc = (pc + 1) & 511;
            continue;
        }
        default: return false;  // BREAK, LITP, the reserved ones: one by one
        }
        write(t);
        pc = (pc + 1) & 511;
    }
    return false;
}

bool RunShader(const ShaderUnit& s, uint32_t entry, const float in[16][4], float out[16][4]) {
    ShaderProgram p;
    p.Load(s);
    float r[kShaderRegs][4] = {};
    std::memcpy(r, in, 16 * 16);
    std::memcpy(r[0x20], s.f, sizeof s.f);
    std::memcpy(r[kShaderOut], out, 16 * 16);
    const bool ok = p.Run(s, entry, r);
    std::memcpy(out, r[kShaderOut], 16 * 16);
    return ok;
}

} // namespace personarm::ctr::gpu
