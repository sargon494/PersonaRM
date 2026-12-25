// The PICA200 vertex shader, interpreted: 3dbrew.org, "GPU/Shader Instruction Set - Opcodes". Inputs v0-v15, temporaries
// r0-r15, float uniforms c0-c95, outputs o0-o15; the swizzle table holds each instruction's operand descriptor.
// Multiplication follows the PICA's rule that 0 * inf is 0. Geometry shader instructions (EMIT, SETEMIT) are not
// here: SMT IV's title screen draws without one.

#include <cmath>
#include <cstring>

#include "ctr/gpu/pica.h"

namespace personarm::ctr::gpu {

namespace {
float Mul(float a, float b) {
    const float r = a * b;
    return std::isnan(r) && !std::isnan(a) && !std::isnan(b) ? 0.0f : r;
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
} // namespace

bool RunShader(const ShaderUnit& s, uint32_t entry, const float in[16][4], float out[16][4]) {
    float temp[16][4] = {};
    int a0[2] = {0, 0}, al = 0;
    bool cmp[2] = {false, false};
    Stack stack;
    uint32_t pc = entry & 511;

    auto source = [&](uint32_t reg, int offset, float* v) {
        if (reg < 0x10) std::memcpy(v, in[reg], 16);
        else if (reg < 0x20) std::memcpy(v, temp[reg - 0x10], 16);
        else {
            const int i = int(reg - 0x20) + offset;
            if (i >= 0 && i < 96) std::memcpy(v, s.f[i], 16);
            else v[0] = v[1] = v[2] = v[3] = 1.0f;  // outside the uniforms reads as ones
        }
    };
    // a source through its swizzle and negation: selector bits 8 (x highest), negate bit just below
    auto operand = [&](uint32_t reg, int offset, uint32_t desc, int which, float* v) {
        float raw[4];
        source(reg, offset, raw);
        const uint32_t base = 4 + uint32_t(which) * 9;  // src1 at bit 4, src2 at 13, src3 at 22
        const uint32_t sel = desc >> (base + 1) & 0xFF;
        const bool neg = desc >> base & 1;
        for (int c = 0; c < 4; ++c) {
            v[c] = raw[sel >> (2 * (3 - c)) & 3];
            if (neg) v[c] = -v[c];
        }
    };
    auto write = [&](uint32_t dest, uint32_t desc, const float* v) {
        float* d = dest < 0x10 ? out[dest] : temp[dest & 0xF];
        for (int c = 0; c < 4; ++c)
            if (desc & (8u >> c)) d[c] = v[c];
    };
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
        const uint32_t w = s.code[pc], op = w >> 26;
        const int idx = op >= 0x30 ? int(w >> 22 & 3) : int(w >> 19 & 3);
        const int offset = idx == 1 ? a0[0] : idx == 2 ? a0[1] : idx == 3 ? al : 0;
        float x[4], y[4], z[4], r[4];

        if (op < 0x20 || op >= 0x2E) {  // arithmetic
            if (op >= 0x30) {  // MAD / MADI: src1 5 bits, the 7-bit source takes the offset
                const uint32_t desc = s.swizzle[w & 0x1F], dest = w >> 24 & 0x1F;
                const bool inverted = op < 0x38;
                const uint32_t s1 = w >> 17 & 0x1F;
                const uint32_t s2 = inverted ? w >> 12 & 0x1F : w >> 10 & 0x7F;
                const uint32_t s3 = inverted ? w >> 5 & 0x7F : w >> 5 & 0x1F;
                operand(s1, 0, desc, 0, x);
                operand(s2, inverted ? 0 : offset, desc, 1, y);
                operand(s3, inverted ? offset : 0, desc, 2, z);
                for (int c = 0; c < 4; ++c) r[c] = Mul(x[c], y[c]) + z[c];
                write(dest, desc, r);
                ++pc;
                continue;
            }
            const uint32_t desc = s.swizzle[w & 0x7F], dest = w >> 21 & 0x1F;
            const bool inverted = op == 0x18 || op == 0x19 || op == 0x1A || op == 0x1B;
            const uint32_t s1 = inverted ? w >> 14 & 0x1F : w >> 12 & 0x7F;
            const uint32_t s2 = inverted ? w >> 7 & 0x7F : w >> 7 & 0x1F;
            operand(s1, inverted ? 0 : offset, desc, 0, x);
            operand(s2, inverted ? offset : 0, desc, 1, y);
            auto all = [&](float v) { r[0] = r[1] = r[2] = r[3] = v; };
            switch (op) {
            case 0x00: for (int c = 0; c < 4; ++c) r[c] = x[c] + y[c]; break;                      // ADD
            case 0x01: all(Mul(x[0], y[0]) + Mul(x[1], y[1]) + Mul(x[2], y[2])); break;            // DP3
            case 0x02: all(Mul(x[0], y[0]) + Mul(x[1], y[1]) + Mul(x[2], y[2]) + Mul(x[3], y[3])); break;  // DP4
            case 0x03: case 0x18: all(Mul(x[0], y[0]) + Mul(x[1], y[1]) + Mul(x[2], y[2]) + y[3]); break;  // DPH(I)
            case 0x04: case 0x19: r[0] = 1; r[1] = Mul(x[1], y[1]); r[2] = x[2]; r[3] = y[3]; break;      // DST(I)
            case 0x05: all(std::exp2(x[0])); break;                                                // EX2
            case 0x06: all(std::log2(x[0])); break;                                                // LG2
            case 0x08: for (int c = 0; c < 4; ++c) r[c] = Mul(x[c], y[c]); break;                  // MUL
            case 0x09: case 0x1A: for (int c = 0; c < 4; ++c) r[c] = x[c] >= y[c] ? 1.0f : 0.0f; break;  // SGE(I)
            case 0x0A: case 0x1B: for (int c = 0; c < 4; ++c) r[c] = x[c] < y[c] ? 1.0f : 0.0f; break;   // SLT(I)
            case 0x0B: for (int c = 0; c < 4; ++c) r[c] = std::floor(x[c]); break;                 // FLR
            case 0x0C: for (int c = 0; c < 4; ++c) r[c] = x[c] > y[c] ? x[c] : y[c]; break;        // MAX
            case 0x0D: for (int c = 0; c < 4; ++c) r[c] = x[c] < y[c] ? x[c] : y[c]; break;        // MIN
            case 0x0E: all(1.0f / x[0]); break;                                                    // RCP
            case 0x0F: all(1.0f / std::sqrt(x[0])); break;                                         // RSQ
            case 0x12:                                                                             // MOVA
                if (desc & 8) a0[0] = int(x[0]);
                if (desc & 4) a0[1] = int(x[1]);
                ++pc;
                continue;
            case 0x13: std::memcpy(r, x, 16); break;                                               // MOV
            case 0x2E: case 0x2F: {                                                                // CMP
                for (int c = 0; c < 2; ++c) {
                    const uint32_t f = c == 0 ? w >> 24 & 7 : w >> 21 & 7;
                    const float p = x[c], q = y[c];
                    cmp[c] = f == 0 ? p == q : f == 1 ? p != q : f == 2 ? p < q : f == 3 ? p <= q : f == 4 ? p > q : f == 5 ? p >= q : true;
                }
                ++pc;
                continue;
            }
            default: return false;  // LITP and the reserved ones
            }
            write(dest, desc, r);
            ++pc;
            continue;
        }

        const uint32_t dest = w >> 10 & 0xFFF, num = w & 0xFF;
        switch (op) {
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
        case 0x24: call(dest, num, pc + 1, 0, 0); break;                                    // CALL
        case 0x25: if (condition(w)) call(dest, num, pc + 1, 0, 0); break;                  // CALLC
        case 0x26: if (s.b >> (w >> 22 & 0xF) & 1) call(dest, num, pc + 1, 0, 0); break;    // CALLU
        case 0x27: case 0x28: {                                                             // IFU / IFC
            const bool yes = op == 0x27 ? (s.b >> (w >> 22 & 0xF) & 1) != 0 : condition(w);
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
        case 0x2A: case 0x2B: break;  // EMIT / SETEMIT: geometry shaders only
        case 0x2C: if (condition(w)) pc = (dest - 1) & 511; break;                                       // JMPC
        case 0x2D: if (((s.b >> (w >> 22 & 0xF)) & 1) == !(num & 1)) pc = (dest - 1) & 511; break;       // JMPU
        default: return false;
        }
        if (overflow) return false;
        pc = (pc + 1) & 511;
    }
    return false;
}

} // namespace personarm::ctr::gpu
