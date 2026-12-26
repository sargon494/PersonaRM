// The vertex shader against the interpreter it replaced (kept below as it was, the reference): random programs of
// every instruction (random words, so every field and swizzle), structured flow control, special values (0 * inf,
// NaN, infinities, denormals) and relative addressing, one by one (RunShader, ShaderProgram::Run) and kShaderLanes at
// a time (ShaderProgram::RunBatch, lanes taking different sides of IFC and CALLC). No game data.
#undef NDEBUG
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "ctr/gpu/pica.h"

using namespace personarm::ctr::gpu;

static int g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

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

bool ReferenceShader(const ShaderUnit& s, uint32_t entry, const float in[16][4], float out[16][4]) {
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

} // namespace

namespace {
std::mt19937 g_rng(1234);
uint32_t Rand(uint32_t n) { return uint32_t(g_rng() % n); }

float Value() {
    static const float kSpecial[] = {0.0f, -0.0f, 1.0f, -1.0f, 0.5f, 2.0f, 3.0f, -2.5f, INFINITY, -INFINITY, NAN, 1e-40f, 100.0f, 7.0f};
    if (Rand(3) == 0) return kSpecial[Rand(sizeof kSpecial / sizeof *kSpecial)];
    if (Rand(2) == 0) return float(int(Rand(12)) - 2);  // small integers: MOVA offsets, equal comparisons
    return std::uniform_real_distribution<float>(-4.0f, 4.0f)(g_rng);
}

uint32_t Flow(uint32_t op, uint32_t id, uint32_t dest, uint32_t num) { return op << 26 | id << 22 | dest << 10 | num; }
uint32_t Conditional(uint32_t op, uint32_t dest, uint32_t num) { return op << 26 | Rand(16) << 22 | dest << 10 | num; }  // refx, refy, mode

// one arithmetic instruction, a random word under a random opcode (LITP and the reserved ones now and then)
uint32_t Arithmetic() {
    static const uint32_t kOps[] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,
                                    0x12, 0x13, 0x13, 0x13, 0x18, 0x19, 0x1A, 0x1B, 0x2E, 0x2E, 0x2F, 0x30, 0x38, 0x3C};
    const uint32_t op = Rand(200) == 0 ? 0x07 : kOps[Rand(sizeof kOps / sizeof *kOps)];
    uint32_t w = op << 26 | (g_rng() & 0x03FFFFFF);
    if (op >= 0x30) w = (op | Rand(16)) << 26 | (g_rng() & 0x03FFFFFF);  // MAD's opcode is 3 bits: the rest are fields
    if (Rand(4)) w &= ~(op >= 0x30 ? 3u << 22 : 3u << 19);  // most without relative addressing
    return w;
}

// a block of `len` instructions at code[at...], flow control nested up to `depth`; subroutines at 400 and after
struct Gen {
    uint32_t* code;
    void Block(uint32_t at, uint32_t len, int depth, bool in_loop) {
        const uint32_t end = at + len;
        while (at < end) {
            const uint32_t left = end - at, pick = Rand(20);
            if (depth > 0 && left >= 4 && pick < 2) {  // IFU / IFC: then [at+1, dest), else [dest, dest+num)
                const uint32_t then_len = Rand(left - 2), else_len = Rand(left - 1 - then_len);
                const uint32_t dest = at + 1 + then_len;
                code[at] = pick == 0 ? Flow(0x27, Rand(16), dest, else_len) : Conditional(0x28, dest, else_len);
                Block(at + 1, then_len, depth - 1, in_loop);
                Block(dest, else_len, depth - 1, in_loop);
                at = dest + else_len;
            } else if (depth > 0 && left >= 3 && pick == 2) {  // LOOP over [at+1, dest]
                const uint32_t body = 1 + Rand(left - 2), dest = at + body;
                code[at] = Flow(0x29, Rand(4), dest, 0);
                Block(at + 1, body, depth - 1, true);
                at = dest + 1;
            } else if (pick == 3) {  // CALL / CALLC / CALLU into a subroutine
                const uint32_t sub = 400 + 8 * Rand(12);
                const uint32_t op = 0x24 + Rand(3);
                code[at++] = op == 0x25 ? Conditional(op, sub, 1 + Rand(8)) : op == 0x26 ? Flow(op, Rand(16), sub, 1 + Rand(8)) : Flow(op, 0, sub, 1 + Rand(8));
            } else if (pick == 4 && left >= 2) {  // JMPC / JMPU forward, inside this block
                const uint32_t dest = at + 1 + Rand(left);
                code[at++] = Rand(2) ? Conditional(0x2C, dest, 0) : Flow(0x2D, Rand(16), dest, Rand(2));
            } else if (pick == 5 && in_loop) {
                code[at++] = Conditional(0x23, 0, 0);  // BREAKC
            } else if (pick == 6) {
                code[at++] = Flow(0x21, 0, 0, 0);  // NOP
            } else {
                code[at++] = Arithmetic();
            }
        }
    }
};

void RandomUnit(ShaderUnit& s) {
    s = ShaderUnit{};
    for (uint32_t& w : s.swizzle) w = g_rng();
    for (auto& v : s.f)
        for (float& c : v) c = Value();
    for (auto& i : s.i) { i[0] = uint8_t(Rand(4)); i[1] = uint8_t(Rand(8)); i[2] = uint8_t(Rand(3)); i[3] = 0; }
    s.b = uint16_t(g_rng());
    Gen g{s.code};
    const uint32_t len = 4 + Rand(60);
    g.Block(0, len, 3, false);
    s.code[len] = Flow(0x22, 0, 0, 0);  // END
    for (uint32_t at = 400; at < 496; ++at) s.code[at] = Rand(30) == 0 ? Flow(0x22, 0, 0, 0) : Arithmetic();
}

bool Same(const float a[16][4], const float b[16][4]) {
    for (int i = 0; i < 16; ++i)
        for (int c = 0; c < 4; ++c) {
            const float x = a[i][c], y = b[i][c];
            if (std::isnan(x) ? !std::isnan(y) : std::memcmp(&x, &y, 4) != 0) return false;  // any NaN for a NaN
        }
    return true;
}
} // namespace

int main() {
    int together = 0, batches = 0;
    for (int program = 0; program < 3000; ++program) {
        ShaderUnit s;
        RandomUnit(s);
        ShaderProgram p;
        p.Load(s);
        static ShaderBatch b;
        std::memset(&b, 0, sizeof b);
        for (int q = 0x20; q < 0x80; ++q)
            for (int c = 0; c < 4; ++c)
                for (int l = 0; l < kShaderLanes; ++l) b.r[q][c][l] = s.f[q - 0x20][c];
        float in[kShaderLanes][16][4], want[kShaderLanes][16][4];
        bool ok[kShaderLanes];
        const bool alike = program % 2 == 0;  // half the batches the same vertex in every lane but one component
        for (int l = 0; l < kShaderLanes; ++l) {
            for (int i = 0; i < 16; ++i)
                for (int c = 0; c < 4; ++c) in[l][i][c] = alike && l > 0 ? in[0][i][c] : Value();
            if (alike && l > 0) in[l][Rand(16)][Rand(4)] = Value();
        }
        for (int l = 0; l < kShaderLanes; ++l) {
            float ref[16][4] = {}, got[16][4] = {};
            const bool r1 = ReferenceShader(s, 0, in[l], ref);
            CHECK(RunShader(s, 0, in[l], got) == r1);  // one by one
            CHECK(Same(ref, got));
            float r[kShaderRegs][4] = {};
            std::memcpy(r, in[l], sizeof in[l]);
            std::memcpy(r[0x20], s.f, sizeof s.f);
            CHECK(p.Run(s, 0, r) == r1);
            CHECK(Same(ref, r + kShaderOut));
            for (int i = 0; i < 16; ++i)
                for (int c = 0; c < 4; ++c) b.r[i][c][l] = in[l][i][c];
            std::memcpy(want[l], ref, sizeof ref);
            ok[l] = r1;
        }
        ++batches;
        if (!p.RunBatch(s, 0, b)) continue;  // they could not run together: the caller runs them one by one
        ++together;
        for (int l = 0; l < kShaderLanes; ++l) {
            float got[16][4];
            for (int i = 0; i < 16; ++i)
                for (int c = 0; c < 4; ++c) got[i][c] = b.r[kShaderOut + i][c][l];
            CHECK(ok[l]);  // together only when every lane finished
            CHECK(Same(want[l], got));
        }
    }
    std::printf("unit_test_ctr_shader: %d checks passed; %d of %d batches ran together\n", g_checks, together, batches);
    CHECK(together > batches / 4);
    return 0;
}
