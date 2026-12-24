// The ARM11 interpreter (interpreter.h). Decoding follows the ARM Architecture Reference Manual (ARMv6, ARM DDI
// 0100I); where the manual leaves a choice the behaviour is the recompiled code's, so that an instruction gives the
// same result whichever of the two runs it: 3dsrecomp's code generator and abi/recomp.h (VFP rounding once per
// operation, flush-to-zero on results only, the short vectors, the media helpers, the ldrex/strex monitor) and
// Zakuro's zakuro-cpu, which that generator follows (Copyright (c) fearkov, MIT, see THIRD_PARTY_NOTICES.md).
// No decode cache: the game runs a fraction of a percent of its instructions here.

#include "ctr/runtime/interpreter.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace personarm::ctr {

namespace {

// -- memory, as recomp.h's mem_read / mem_write -------------------------------------------------------------------

uint8_t Read8(Context* c, uint32_t a) {
    uint8_t* p = c->read_pages[a >> 12];
    return p ? p[a & 0xFFF] : c->host->read8(c, a);
}
uint16_t Read16(Context* c, uint32_t a) {
    uint8_t* p = c->read_pages[a >> 12];
    if (!p || (a & 0xFFF) > 0xFFE) return c->host->read16(c, a);
    uint16_t v;
    std::memcpy(&v, p + (a & 0xFFF), 2);
    return v;
}
uint32_t Read32(Context* c, uint32_t a) {
    uint8_t* p = c->read_pages[a >> 12];
    if (!p || (a & 0xFFF) > 0xFFC) return c->host->read32(c, a);
    uint32_t v;
    std::memcpy(&v, p + (a & 0xFFF), 4);
    return v;
}
void Write8(Context* c, uint32_t a, uint8_t v) {
    uint8_t* p = c->write_pages[a >> 12];
    if (p) p[a & 0xFFF] = v;
    else c->host->write8(c, a, v);
}
void Write16(Context* c, uint32_t a, uint16_t v) {
    uint8_t* p = c->write_pages[a >> 12];
    if (p && (a & 0xFFF) <= 0xFFE) std::memcpy(p + (a & 0xFFF), &v, 2);
    else c->host->write16(c, a, v);
}
void Write32(Context* c, uint32_t a, uint32_t v) {
    uint8_t* p = c->write_pages[a >> 12];
    if (p && (a & 0xFFF) <= 0xFFC) std::memcpy(p + (a & 0xFFF), &v, 4);
    else c->host->write32(c, a, v);
}

// -- the instruction being run ------------------------------------------------------------------------------------

struct Cpu {
    Context* c;
    uint32_t* r;     // r[15] reads as the instruction's address + 8 (ARM) or + 4 (Thumb) while it runs
    uint32_t pc;     // the instruction's address
    uint32_t op;
    std::string* err;
    bool branched = false;
};

bool Fail(Cpu& s, const char* what) {
    char b[128];
    if (s.c->thumb) std::snprintf(b, sizeof b, "%s 0x%04X at 0x%08X (Thumb)", what, s.op, s.pc);
    else std::snprintf(b, sizeof b, "%s 0x%08X at 0x%08X", what, s.op, s.pc);
    *s.err = b;
    return false;
}
bool Undefined(Cpu& s) { return Fail(s, "the interpreter has no instruction"); }

void Branch(Cpu& s, uint32_t to) {
    s.r[15] = to & (s.c->thumb ? ~1u : ~3u);
    s.branched = true;
}
void BranchExchange(Cpu& s, uint32_t to) {
    s.c->thumb = to & 1;
    Branch(s, to);
}
// a data-processing or move result: no interworking on ARMv6
void SetReg(Cpu& s, uint32_t n, uint32_t v) {
    if (n == 15) Branch(s, v);
    else s.r[n] = v;
}
// a load: bit 0 picks the state for r15 (LoadWritePC)
void LoadReg(Cpu& s, uint32_t n, uint32_t v) {
    if (n == 15) BranchExchange(s, v);
    else s.r[n] = v;
}

uint32_t Ror(uint32_t v, uint32_t n) {
    n &= 31;
    return n ? (v >> n) | (v << (32 - n)) : v;
}
uint32_t Bswap(uint32_t v) { return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24); }
uint32_t Count(uint32_t list) {
    uint32_t n = 0;
    for (; list; list &= list - 1) ++n;
    return n;
}
void SetNZ(Context* c, uint32_t v) {
    c->n = uint8_t(v >> 31);
    c->z = v == 0;
}
uint32_t AddCarry(uint32_t a, uint32_t b, uint32_t carry, uint8_t* c, uint8_t* v) {
    const uint64_t sum = uint64_t(a) + b + carry;
    const uint32_t r = uint32_t(sum);
    *c = uint8_t(sum >> 32);
    *v = uint8_t(((a ^ r) & (b ^ r)) >> 31);
    return r;
}
bool Passed(const Context* c, uint32_t cond) {
    switch (cond) {
    case 0x0: return c->z;
    case 0x1: return !c->z;
    case 0x2: return c->c;
    case 0x3: return !c->c;
    case 0x4: return c->n;
    case 0x5: return !c->n;
    case 0x6: return c->v;
    case 0x7: return !c->v;
    case 0x8: return c->c && !c->z;
    case 0x9: return !c->c || c->z;
    case 0xA: return c->n == c->v;
    case 0xB: return c->n != c->v;
    case 0xC: return !c->z && c->n == c->v;
    case 0xD: return c->z || c->n != c->v;
    default: return true;
    }
}

// an immediate shift: LSR/ASR #0 mean 32, ROR #0 is RRX
uint32_t ShiftImm(const Context* c, uint32_t v, uint32_t type, uint32_t n, uint8_t* carry) {
    switch (type) {
    case 0:
        if (!n) return v;
        *carry = (v >> (32 - n)) & 1;
        return v << n;
    case 1:
        if (!n) { *carry = uint8_t(v >> 31); return 0; }
        *carry = (v >> (n - 1)) & 1;
        return v >> n;
    case 2:
        if (!n) n = 32;
        *carry = uint8_t((int64_t(int32_t(v)) >> (n - 1)) & 1);
        return uint32_t(int64_t(int32_t(v)) >> n);
    default:
        if (!n) { *carry = v & 1; return uint32_t(c->c) << 31 | v >> 1; }
        *carry = (v >> (n - 1)) & 1;
        return Ror(v, n);
    }
}
// a shift by a register's bottom byte
uint32_t ShiftReg(uint32_t v, uint32_t type, uint32_t n, uint8_t* carry) {
    n &= 0xFF;
    if (!n) return v;
    switch (type) {
    case 0:
        if (n < 32) { *carry = (v >> (32 - n)) & 1; return v << n; }
        *carry = n == 32 ? v & 1 : 0;
        return 0;
    case 1:
        if (n < 32) { *carry = (v >> (n - 1)) & 1; return v >> n; }
        *carry = n == 32 ? uint8_t(v >> 31) : 0;
        return 0;
    case 2:
        if (n >= 32) n = 32;
        *carry = uint8_t((int64_t(int32_t(v)) >> (n - 1)) & 1);
        return uint32_t(int64_t(int32_t(v)) >> n);
    default:
        n &= 31;
        if (!n) { *carry = uint8_t(v >> 31); return v; }
        *carry = (v >> (n - 1)) & 1;
        return Ror(v, n);
    }
}

// -- saturation and the media helpers, from recomp.h ---------------------------------------------------------------

uint32_t Saturate(Context* c, int64_t v) {
    if (v > INT32_MAX) { c->q = 1; return 0x7FFFFFFFu; }
    if (v < INT32_MIN) { c->q = 1; return 0x80000000u; }
    return uint32_t(int32_t(v));
}
uint32_t Accumulate(Context* c, int64_t v) {
    if (v != int32_t(v)) c->q = 1;
    return uint32_t(v);
}
int64_t Half(uint32_t v, bool top) { return int16_t(top ? v >> 16 : v); }
int64_t SatSigned(int64_t v, uint32_t bits, bool* sat) {
    const int64_t max = (int64_t(1) << (bits - 1)) - 1, min = -(int64_t(1) << (bits - 1));
    if (v > max) { *sat = true; return max; }
    if (v < min) { *sat = true; return min; }
    return v;
}
int64_t SatUnsigned(int64_t v, uint32_t bits, bool* sat) {
    const int64_t max = (int64_t(1) << bits) - 1;
    if (v > max) { *sat = true; return max; }
    if (v < 0) { *sat = true; return 0; }
    return v;
}
uint32_t Lane(uint32_t a, uint32_t b, int width, bool sub, bool is_signed, bool saturating, bool halving, bool* ge) {
    const uint32_t mask = width == 16 ? 0xFFFFu : 0xFFu;
    int32_t wide;
    if (is_signed) {
        const int32_t x = width == 16 ? int16_t(a) : int8_t(a), y = width == 16 ? int16_t(b) : int8_t(b);
        wide = sub ? x - y : x + y;
        *ge = wide >= 0;
    } else {
        const int32_t x = int32_t(a & mask), y = int32_t(b & mask);
        wide = sub ? x - y : x + y;
        *ge = sub ? wide >= 0 : wide > int32_t(mask);
    }
    bool unused = false;
    int64_t v = wide;
    if (halving) v = wide >> 1;
    else if (saturating) v = is_signed ? SatSigned(wide, width, &unused) : SatUnsigned(wide, width, &unused);
    return uint32_t(v) & mask;
}
// the ARMv6 parallel additions and subtractions: op1 = bits 22:20 (S Q SH U UQ UH), op2 = bits 7:5
uint32_t Parallel(Context* c, uint32_t op1, uint32_t op2, uint32_t a, uint32_t b) {
    const bool is_signed = !(op1 & 4), saturating = (op1 & 3) == 2, halving = (op1 & 3) == 3;
    uint32_t result = 0, ge = 0;
    bool g = false;
    if (op2 <= 3) {
        const bool cross = op2 == 1 || op2 == 2;
        const uint32_t b_lo = cross ? b >> 16 : b & 0xFFFF, b_hi = cross ? b & 0xFFFF : b >> 16;
        result = Lane(a & 0xFFFF, b_lo, 16, op2 == 1 || op2 == 3, is_signed, saturating, halving, &g);
        if (g) ge |= 3;
        result |= Lane(a >> 16, b_hi, 16, op2 == 2 || op2 == 3, is_signed, saturating, halving, &g) << 16;
        if (g) ge |= 12;
    } else {
        for (int i = 0; i < 4; i++) {
            result |= Lane(a >> (8 * i), b >> (8 * i), 8, op2 == 7, is_signed, saturating, halving, &g) << (8 * i);
            if (g) ge |= 1u << i;
        }
    }
    if (!saturating && !halving) c->ge = uint8_t(ge);
    return result;
}
uint32_t AddHalves(uint32_t a, uint32_t b) { return ((a + b) & 0xFFFF) | (((a >> 16) + (b >> 16)) << 16); }

// -- VFPv2 ------------------------------------------------------------------------------------------------------

constexpr uint32_t kFz = 1u << 24, kLen = 7u << 16;

float GetS(const Context* c, uint32_t r) {
    float f;
    std::memcpy(&f, &c->vfp[r & 31], 4);
    return f;
}
double GetD(const Context* c, uint32_t d) {
    d &= 15;
    const uint64_t u = c->vfp[2 * d] | uint64_t(c->vfp[2 * d + 1]) << 32;
    double v;
    std::memcpy(&v, &u, 8);
    return v;
}
void SetS(Context* c, uint32_t r, float v) {
    uint32_t u;
    std::memcpy(&u, &v, 4);
    if ((*c->fpscr & kFz) && !(u & 0x7F800000u)) u &= 0x80000000u;
    c->vfp[r & 31] = u;
}
void SetD(Context* c, uint32_t d, double v) {
    uint64_t u;
    std::memcpy(&u, &v, 8);
    if ((*c->fpscr & kFz) && !(u & 0x7FF0000000000000ull)) u &= 0x8000000000000000ull;
    d &= 15;
    c->vfp[2 * d] = uint32_t(u);
    c->vfp[2 * d + 1] = uint32_t(u >> 32);
}
// operations numbered as recomp.h's vfp_apply: 0-3 multiply-accumulate, 4-5 multiply, 6-7 add, 8 divide,
// 9 move, 10 abs, 11 negate, 12 square root
float ApplyS(uint32_t op, float a, float b, float acc) {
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
    default: return std::sqrt(b);
    }
}
double ApplyD(uint32_t op, double a, double b, double acc) {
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
    default: return std::sqrt(b);
    }
}
// one element: moves and signs change bits only, the rest is arithmetic rounded once
void Element(Context* c, uint32_t op, bool dbl, uint32_t d, uint32_t n, uint32_t m) {
    if (op >= 9 && op <= 11) {
        if (dbl) {
            const uint32_t low = c->vfp[2 * (m & 15)], high = c->vfp[2 * (m & 15) + 1];
            c->vfp[2 * (d & 15)] = low;
            c->vfp[2 * (d & 15) + 1] = op == 9 ? high : op == 10 ? high & 0x7FFFFFFFu : high ^ 0x80000000u;
        } else {
            const uint32_t bits = c->vfp[m & 31];
            c->vfp[d & 31] = op == 9 ? bits : op == 10 ? bits & 0x7FFFFFFFu : bits ^ 0x80000000u;
        }
    } else if (dbl) {
        SetD(c, d, ApplyD(op, GetD(c, n), GetD(c, m), GetD(c, d)));
    } else {
        SetS(c, d, ApplyS(op, GetS(c, n), GetS(c, m), GetS(c, d)));
    }
}
uint32_t Step(uint32_t reg, uint32_t bank, uint32_t i, uint32_t stride) { return (reg & ~(bank - 1)) | ((reg + i * stride) & (bank - 1)); }
// a short vector when fpscr has a length and the destination is past the first bank, as recomp.h's vfp_vector
void Arith(Context* c, uint32_t op, bool dbl, uint32_t d, uint32_t n, uint32_t m) {
    const uint32_t bank = dbl ? 4 : 8;
    const uint32_t fpscr = *c->fpscr;
    if (!(fpscr & kLen) || (dbl ? d & 15 : d) < bank) { Element(c, op, dbl, d, n, m); return; }
    const uint32_t length = ((fpscr >> 16) & 7) + 1, stride = ((fpscr >> 20) & 3) == 3 ? 2 : 1;
    if (dbl) { d &= 15; n &= 15; m &= 15; }
    for (uint32_t i = 0; i < length; i++) {
        const uint32_t dd = Step(d, bank, i, stride), nn = Step(n, bank, i, stride);
        const uint32_t mm = m < bank ? m : Step(m, bank, i, stride);
        Element(c, op, dbl, dd, nn, mm);
    }
}
void Compare(Context* c, double a, double b) {
    const uint32_t flags = (a != a || b != b) ? 0x3 : a == b ? 0x6 : a < b ? 0x8 : 0x2;
    *c->fpscr = (*c->fpscr & 0x0FFFFFFFu) | flags << 28;
}
uint32_t ToS32(double v) {
    if (v != v) return 0;
    if (v >= 2147483647.0) return 0x7FFFFFFFu;
    if (v <= -2147483648.0) return 0x80000000u;
    return uint32_t(int32_t(v));
}
uint32_t ToU32(double v) {
    if (v != v) return 0;
    if (v >= 4294967295.0) return 0xFFFFFFFFu;
    if (v <= 0.0) return 0;
    return uint32_t(v);
}
// fpscr's rounding mode, for the conversions to an integer that do not round toward zero
double Round(double v, uint32_t fpscr) {
    switch ((fpscr >> 22) & 3) {
    case 0: return std::nearbyint(v);  // the host rounds to nearest, ties to even, as the console's default
    case 1: return std::ceil(v);
    case 2: return std::floor(v);
    default: return std::trunc(v);
    }
}

uint32_t SReg(uint32_t v, bool extra) { return ((v << 1) | uint32_t(extra)) & 31; }

bool VfpData(Cpu& s, uint32_t op) {
    Context* c = s.c;
    const uint32_t cp = (op >> 8) & 0xF;
    if (cp != 10 && cp != 11) return Undefined(s);
    const bool dbl = cp == 11;
    const uint32_t vd = (op >> 12) & 0xF, vn = (op >> 16) & 0xF, vm = op & 0xF;
    const bool dbit = op & (1u << 22), nbit = op & (1u << 7), mbit = op & (1u << 5);
    const uint32_t rd = dbl ? vd : SReg(vd, dbit), rn = dbl ? vn : SReg(vn, nbit), rm = dbl ? vm : SReg(vm, mbit);
    const bool neg = op & (1u << 6);
    uint32_t operation;
    switch ((op >> 20) & 0xB) {
    case 0x0: operation = neg ? 1 : 0; break;
    case 0x1: operation = neg ? 3 : 2; break;
    case 0x2: operation = neg ? 5 : 4; break;
    case 0x3: operation = neg ? 7 : 6; break;
    case 0x8:
        if (neg) return Undefined(s);
        operation = 8;
        break;
    case 0xB: {
        if (!neg) return Undefined(s);  // VFPv3's vmov immediate
        const bool top = op & (1u << 7);
        switch (vn) {
        case 0x0: case 0x1:  // vmov, vabs, vneg, vsqrt
            Arith(c, 9 + ((vn & 1) << 1 | uint32_t(top)), dbl, rd, rd, rm);
            return true;
        case 0x4: case 0x5: {  // vcmp(e), against a register or zero
            const double a = dbl ? GetD(c, rd) : double(GetS(c, rd));
            const double b = vn == 5 ? 0.0 : dbl ? GetD(c, rm) : double(GetS(c, rm));
            Compare(c, a, b);
            return true;
        }
        case 0x7:  // vcvt between single and double
            if (!top) return Undefined(s);
            if (dbl) SetS(c, SReg(vd, dbit), float(GetD(c, rm)));
            else SetD(c, vd, double(GetS(c, SReg(vm, mbit))));
            return true;
        case 0x8: {  // vcvt from an integer, signed when bit 7 is set
            const uint32_t bits = c->vfp[SReg(vm, mbit)];
            const double v = top ? double(int32_t(bits)) : double(bits);
            if (dbl) SetD(c, vd, v);
            else SetS(c, rd, float(v));
            return true;
        }
        case 0xC: case 0xD: {  // vcvt to an integer, toward zero with bit 7, else in fpscr's mode
            double v = dbl ? GetD(c, rm) : double(GetS(c, rm));
            if (!top && v == v) v = Round(v, *c->fpscr);
            c->vfp[SReg(vd, dbit)] = (vn & 1) ? ToS32(v) : ToU32(v);
            return true;
        }
        default: return Undefined(s);
        }
    }
    default: return Undefined(s);
    }
    Arith(c, operation, dbl, rd, rn, rm);
    return true;
}

// mrc / mcr on coprocessors 10 and 11: vmov between core and VFP registers, vmrs / vmsr
bool VfpTransfer(Cpu& s, uint32_t op) {
    Context* c = s.c;
    const uint32_t cp = (op >> 8) & 0xF, opc1 = (op >> 21) & 7, rt = (op >> 12) & 0xF, vn = (op >> 16) & 0xF;
    const bool load = op & (1u << 20);
    if (cp != 10 && cp != 11) return Undefined(s);
    if (opc1 == 7) {
        if (vn == 1) {  // fpscr
            if (!load) *c->fpscr = s.r[rt];
            else if (rt == 15) {
                const uint32_t f = *c->fpscr;
                c->n = f >> 31; c->z = (f >> 30) & 1; c->c = (f >> 29) & 1; c->v = (f >> 28) & 1;
            } else s.r[rt] = *c->fpscr;
            return true;
        }
        if (vn == 0 && load && rt != 15) { s.r[rt] = 0x410120B4; return true; }  // fpsid: ARM VFP11
        if (vn == 8) {                                                       // fpexc: enabled, writes ignored
            if (load && rt != 15) s.r[rt] = 0x40000000;
            return true;
        }
        return Undefined(s);
    }
    if (rt == 15) return Undefined(s);
    uint32_t index;
    if (cp == 10 && opc1 == 0) index = SReg(vn, op & (1u << 7));            // vmov rt <-> sN
    else if (cp == 11 && opc1 <= 1) index = (2 * vn + opc1) & 31;          // vmov rt <-> dN[opc1]
    else return Undefined(s);
    if (load) s.r[rt] = c->vfp[index];
    else c->vfp[index] = s.r[rt];
    return true;
}

// ldc / stc on coprocessors 10 and 11: vldr, vstr, vldm, vstm (vpush, vpop), and mcrr / mrrc: vmov with two core
// registers
bool VfpLoadStore(Cpu& s, uint32_t op) {
    Context* c = s.c;
    const uint32_t cp = (op >> 8) & 0xF;
    if (cp != 10 && cp != 11) return Undefined(s);
    const bool dbl = cp == 11, load = op & (1u << 20);
    if (((op >> 21) & 0x7F) == 0x62) {  // mcrr / mrrc
        const uint32_t rt = (op >> 12) & 0xF, rt2 = (op >> 16) & 0xF;
        if (rt == 15 || rt2 == 15) return Undefined(s);
        const uint32_t m = op & 0xF;
        const uint32_t low = dbl ? (2 * m) & 31 : SReg(m, op & (1u << 5)), high = (low + 1) & 31;
        if (load) { s.r[rt] = c->vfp[low]; s.r[rt2] = c->vfp[high]; }
        else { c->vfp[low] = s.r[rt]; c->vfp[high] = s.r[rt2]; }
        return true;
    }
    const bool pre = op & (1u << 24), up = op & (1u << 23), wb = op & (1u << 21);
    const uint32_t rn = (op >> 16) & 0xF, imm = op & 0xFF, offset = imm * 4;
    if (!(pre && !wb) && pre == up) return Undefined(s);  // vldm / vstm count up after or down before
    if (wb && rn == 15) return Undefined(s);
    const uint32_t vd = (op >> 12) & 0xF;
    const uint32_t first = dbl ? vd : SReg(vd, op & (1u << 22));
    const uint32_t count = pre && !wb ? 1 : dbl ? imm / 2 : imm;
    const uint32_t base = s.r[rn];
    uint32_t p = up ? (pre && !wb ? base + offset : base) : base - offset;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t words[2] = {(first + i) & 31, 0};
        uint32_t n = 1;
        if (dbl) { words[0] = ((first + i) * 2) & 31; words[1] = (words[0] + 1) & 31; n = 2; }
        for (uint32_t w = 0; w < n; w++, p += 4) {
            if (load) c->vfp[words[w]] = Read32(c, p);
            else Write32(c, p, c->vfp[words[w]]);
        }
    }
    if (wb) s.r[rn] = up ? base + offset : base - offset;
    return true;
}

// mrc / mcr on cp15: the thread ID registers (c13) and the cache and barrier operations (c7)
bool Cp15(Cpu& s, uint32_t op) {
    const uint32_t opc1 = (op >> 21) & 7, crn = (op >> 16) & 0xF, rt = (op >> 12) & 0xF, opc2 = (op >> 5) & 7;
    const uint32_t crm = op & 0xF;
    const bool load = op & (1u << 20);
    if (opc1 == 0 && crn == 13 && crm == 0 && opc2 >= 2 && opc2 <= 4) {
        if (load) {
            if (rt == 15) return Undefined(s);
            s.r[rt] = opc2 == 3 ? s.c->tls : 0;  // shortcut: only the read-only TLS register is kept; the others read 0
        }
        return true;
    }
    if (opc1 == 0 && crn == 7 && !load) return true;  // the caches and barriers: memory here is always coherent
    return Fail(s, "the interpreter has no cp15 register for");
}

bool Coprocessor(Cpu& s, uint32_t op) {
    switch ((op >> 25) & 7) {
    case 6: return VfpLoadStore(s, op);
    default:
        if (!(op & 0x10)) return VfpData(s, op);
        if (((op >> 8) & 0xF) == 15) return Cp15(s, op);
        return VfpTransfer(s, op);
    }
}

// -- ARM ----------------------------------------------------------------------------------------------------------

uint32_t Cpsr(const Context* c) {
    return uint32_t(c->n) << 31 | uint32_t(c->z) << 30 | uint32_t(c->c) << 29 | uint32_t(c->v) << 28 |
           uint32_t(c->q) << 27 | uint32_t(c->ge & 0xF) << 16 | 0x1Fu;  // system mode, as the recompiled code reads it
}

bool DataProcessing(Cpu& s, uint32_t op) {
    Context* c = s.c;
    const uint32_t opcode = (op >> 21) & 0xF, rn = (op >> 16) & 0xF, rd = (op >> 12) & 0xF;
    const bool S = op & (1u << 20);
    uint8_t carry = c->c;
    uint32_t a = s.r[rn], b;
    if (op & (1u << 25)) {
        const uint32_t rot = ((op >> 8) & 0xF) * 2;
        b = Ror(op & 0xFF, rot);
        if (rot) carry = uint8_t(b >> 31);
    } else if (op & 0x10) {  // shift by a register: r15 reads 12 ahead
        const uint32_t rm = op & 0xF;
        if (rn == 15) a += 4;
        b = ShiftReg(rm == 15 ? s.r[15] + 4 : s.r[rm], (op >> 5) & 3, s.r[(op >> 8) & 0xF], &carry);
    } else {
        b = ShiftImm(c, s.r[op & 0xF], (op >> 5) & 3, (op >> 7) & 31, &carry);
    }
    uint32_t res;
    uint8_t cf = carry, vf = c->v;
    switch (opcode) {
    case 0x0: case 0x8: res = a & b; break;
    case 0x1: case 0x9: res = a ^ b; break;
    case 0x2: case 0xA: res = AddCarry(a, ~b, 1, &cf, &vf); break;
    case 0x3: res = AddCarry(b, ~a, 1, &cf, &vf); break;
    case 0x4: case 0xB: res = AddCarry(a, b, 0, &cf, &vf); break;
    case 0x5: res = AddCarry(a, b, c->c, &cf, &vf); break;
    case 0x6: res = AddCarry(a, ~b, c->c, &cf, &vf); break;
    case 0x7: res = AddCarry(b, ~a, c->c, &cf, &vf); break;
    case 0xC: res = a | b; break;
    case 0xD: res = b; break;
    case 0xE: res = a & ~b; break;
    default: res = ~b; break;
    }
    if (S && rd != 15) {  // with rd = r15 it would return from an exception, which an application never does
        SetNZ(c, res);
        c->c = cf;
        c->v = vf;
    }
    if (opcode < 0x8 || opcode > 0xB) SetReg(s, rd, res);
    return true;
}

bool Multiply(Cpu& s, uint32_t op) {
    Context* c = s.c;
    uint32_t* r = s.r;
    const uint32_t hi = (op >> 16) & 0xF, lo = (op >> 12) & 0xF, rs = (op >> 8) & 0xF, rm = op & 0xF;
    const bool S = op & (1u << 20);
    switch ((op >> 21) & 7) {
    case 0: case 1: {  // mul, mla
        uint32_t v = r[rm] * r[rs];
        if (op & (1u << 21)) v += r[lo];
        r[hi] = v;
        if (S) SetNZ(c, v);
        return true;
    }
    case 2: {  // umaal
        const uint64_t v = uint64_t(r[rm]) * r[rs] + r[lo] + r[hi];
        r[lo] = uint32_t(v);
        r[hi] = uint32_t(v >> 32);
        return true;
    }
    case 4: case 5: case 6: case 7: {  // umull, umlal, smull, smlal
        const bool sign = op & (1u << 22), acc = op & (1u << 21);
        uint64_t v = sign ? uint64_t(int64_t(int32_t(r[rm])) * int32_t(r[rs])) : uint64_t(r[rm]) * r[rs];
        if (acc) v += uint64_t(r[hi]) << 32 | r[lo];
        r[lo] = uint32_t(v);
        r[hi] = uint32_t(v >> 32);
        if (S) { c->n = uint8_t(v >> 63); c->z = v == 0; }
        return true;
    }
    default: return Undefined(s);  // mls is ARMv6T2
    }
}

// swp, ldrex / strex and their sizes
bool Synchronization(Cpu& s, uint32_t op) {
    Context* c = s.c;
    uint32_t* r = s.r;
    const uint32_t rn = (op >> 16) & 0xF, rd = (op >> 12) & 0xF, rm = op & 0xF;
    const uint32_t address = r[rn];
    if (!(op & (1u << 23))) {  // swp, swpb
        if (rd == 15) return Undefined(s);
        if (op & (1u << 22)) {
            const uint8_t v = Read8(c, address);
            Write8(c, address, uint8_t(r[rm]));
            r[rd] = v;
        } else {
            const uint32_t v = Read32(c, address);
            Write32(c, address, r[rm]);
            r[rd] = v;
        }
        return true;
    }
    const uint32_t size = (op >> 21) & 3;  // word, doubleword, byte, halfword
    if (op & (1u << 20)) {
        if (rd == 15 || (size == 1 && rd >= 14)) return Undefined(s);
        c->exclusive = 1;
        c->exclusive_address = address;
        switch (size) {
        case 0: r[rd] = Read32(c, address); break;
        case 1: r[rd] = Read32(c, address); r[rd + 1] = Read32(c, address + 4); break;
        case 2: r[rd] = Read8(c, address); break;
        default: r[rd] = Read16(c, address); break;
        }
        return true;
    }
    if (rd == 15 || (size == 1 && rm >= 14)) return Undefined(s);
    if (c->exclusive && c->exclusive_address == address) {
        switch (size) {
        case 0: Write32(c, address, r[rm]); break;
        case 1: Write32(c, address, r[rm]); Write32(c, address + 4, r[rm + 1]); break;
        case 2: Write8(c, address, uint8_t(r[rm])); break;
        default: Write16(c, address, uint16_t(r[rm])); break;
        }
        c->exclusive = 0;
        r[rd] = 0;
    } else {
        r[rd] = 1;
    }
    return true;
}

// ldrh, strh, ldrsb, ldrsh, ldrd, strd
bool ExtraTransfer(Cpu& s, uint32_t op) {
    Context* c = s.c;
    uint32_t* r = s.r;
    const bool pre = op & (1u << 24), up = op & (1u << 23), wb = !pre || (op & (1u << 21)), load = op & (1u << 20);
    const uint32_t rn = (op >> 16) & 0xF, rd = (op >> 12) & 0xF, sh = (op >> 5) & 3;
    const uint32_t offset = (op & (1u << 22)) ? ((op >> 4) & 0xF0) | (op & 0xF) : r[op & 0xF];
    const uint32_t base = r[rn], moved = up ? base + offset : base - offset, address = pre ? moved : base;
    if (load && sh == 1) { const uint32_t v = Read16(c, address); if (wb) r[rn] = moved; LoadReg(s, rd, v); return true; }
    if (load && sh == 2) { const uint32_t v = uint32_t(int8_t(Read8(c, address))); if (wb) r[rn] = moved; LoadReg(s, rd, v); return true; }
    if (load && sh == 3) { const uint32_t v = uint32_t(int16_t(Read16(c, address))); if (wb) r[rn] = moved; LoadReg(s, rd, v); return true; }
    if (sh == 1) {
        Write16(c, address, uint16_t(rd == 15 ? r[15] + 4 : r[rd]));
        if (wb) r[rn] = moved;
        return true;
    }
    if (rd & 1 || rd == 14) return Undefined(s);
    if (sh == 2) {  // ldrd
        const uint32_t v0 = Read32(c, address), v1 = Read32(c, address + 4);
        if (wb) r[rn] = moved;
        r[rd] = v0;
        r[rd + 1] = v1;
    } else {  // strd
        Write32(c, address, r[rd]);
        Write32(c, address + 4, r[rd + 1]);
        if (wb) r[rn] = moved;
    }
    return true;
}

// ldr, str, ldrb, strb (and the T forms, the same for an application)
bool SingleTransfer(Cpu& s, uint32_t op) {
    Context* c = s.c;
    uint32_t* r = s.r;
    const bool pre = op & (1u << 24), up = op & (1u << 23), byte = op & (1u << 22);
    const bool wb = !pre || (op & (1u << 21)), load = op & (1u << 20);
    const uint32_t rn = (op >> 16) & 0xF, rd = (op >> 12) & 0xF;
    uint32_t offset = op & 0xFFF;
    if (op & (1u << 25)) {
        uint8_t unused = c->c;
        offset = ShiftImm(c, r[op & 0xF], (op >> 5) & 3, (op >> 7) & 31, &unused);
    }
    const uint32_t base = r[rn], moved = up ? base + offset : base - offset, address = pre ? moved : base;
    if (load) {
        const uint32_t v = byte ? Read8(c, address) : Read32(c, address);
        if (wb && rn != 15) r[rn] = moved;
        LoadReg(s, rd, v);
    } else {
        const uint32_t v = rd == 15 ? r[15] : r[rd];
        if (byte) Write8(c, address, uint8_t(v));
        else Write32(c, address, v);
        if (wb && rn != 15) r[rn] = moved;
    }
    return true;
}

// ldm, stm (push, pop)
bool BlockTransfer(Cpu& s, uint32_t op) {
    Context* c = s.c;
    uint32_t* r = s.r;
    const bool pre = op & (1u << 24), up = op & (1u << 23), wb = op & (1u << 21), load = op & (1u << 20);
    const uint32_t rn = (op >> 16) & 0xF, list = op & 0xFFFF, n = Count(list);
    if (!n || (wb && rn == 15)) return Undefined(s);
    const uint32_t base = r[rn];
    uint32_t address = up ? (pre ? base + 4 : base) : (pre ? base - 4 * n : base - 4 * n + 4);
    const uint32_t moved = up ? base + 4 * n : base - 4 * n;
    if (load) {
        uint32_t v[16];
        for (uint32_t i = 0; i < 16; i++)
            if (list & (1u << i)) { v[i] = Read32(c, address); address += 4; }
        if (wb && !(list & (1u << rn))) r[rn] = moved;
        for (uint32_t i = 0; i < 15; i++)
            if (list & (1u << i)) r[i] = v[i];
        if (list & 0x8000) BranchExchange(s, v[15]);
    } else {
        for (uint32_t i = 0; i < 16; i++)
            if (list & (1u << i)) { Write32(c, address, r[i]); address += 4; }
        if (wb) r[rn] = moved;
    }
    return true;
}

// the miscellaneous instructions in the data-processing space: mrs, msr, bx, blx, clz, the saturating
// additions, bkpt and the halfword multiplies
bool Miscellaneous(Cpu& s, uint32_t op) {
    Context* c = s.c;
    uint32_t* r = s.r;
    const uint32_t rd = (op >> 12) & 0xF, rn = (op >> 16) & 0xF, rs = (op >> 8) & 0xF, rm = op & 0xF;
    switch ((op >> 4) & 0xF) {
    case 0x0:
        if (op & (1u << 21)) {  // msr: the flags and ge; the mode, the mask bits and the spsr stay as they are
            const uint32_t v = r[rm];
            if (op & (1u << 22)) return true;
            if (op & (1u << 19)) { c->n = v >> 31; c->z = (v >> 30) & 1; c->c = (v >> 29) & 1; c->v = (v >> 28) & 1; c->q = (v >> 27) & 1; }
            if (op & (1u << 18)) c->ge = (v >> 16) & 0xF;
            return true;
        }
        if (rd == 15) return Undefined(s);
        r[rd] = op & (1u << 22) ? 0 : Cpsr(c);  // mrs; an application has no spsr
        return true;
    case 0x1:
        if (((op >> 21) & 3) == 3) {  // clz
            uint32_t v = r[rm], count = 0;
            if (!v) count = 32;
            else for (; !(v & 0x80000000u); v <<= 1) ++count;
            r[rd] = count;
            return true;
        }
        if (((op >> 21) & 3) != 1) return Undefined(s);
        BranchExchange(s, r[rm]);  // bx
        return true;
    case 0x2:
        if (((op >> 21) & 3) != 1) return Undefined(s);
        BranchExchange(s, r[rm]);  // bxj: no Jazelle, so bx
        return true;
    case 0x3: {
        if (((op >> 21) & 3) != 1) return Undefined(s);
        const uint32_t to = r[rm];  // blx
        r[14] = s.pc + 4;
        BranchExchange(s, to);
        return true;
    }
    case 0x5: {  // qadd, qsub, qdadd, qdsub
        const uint32_t k = (op >> 21) & 3;
        int64_t b = int32_t(r[rn]);
        if (k & 2) b = int32_t(Saturate(c, 2 * b));
        r[rd] = Saturate(c, (k & 1) ? int64_t(int32_t(r[rm])) - b : int64_t(int32_t(r[rm])) + b);
        return true;
    }
    case 0x7: return Fail(s, "breakpoint");
    default:
        break;
    }
    if ((op & 0x90) != 0x80) return Undefined(s);
    const bool x = op & (1u << 5), y = op & (1u << 6);
    const uint32_t hi = rn, lo = rd;
    switch ((op >> 21) & 3) {
    case 0:  // smla<x><y>
        r[hi] = Accumulate(c, Half(r[rm], x) * Half(r[rs], y) + int32_t(r[lo]));
        return true;
    case 1: {
        const int64_t product = (int64_t(int32_t(r[rm])) * Half(r[rs], y)) >> 16;
        if (x) r[hi] = uint32_t(product);  // smulw<y>
        else r[hi] = Accumulate(c, product + int32_t(r[lo]));  // smlaw<y>
        return true;
    }
    case 2: {  // smlal<x><y>
        const uint64_t v = (uint64_t(r[hi]) << 32 | r[lo]) + uint64_t(Half(r[rm], x) * Half(r[rs], y));
        r[lo] = uint32_t(v);
        r[hi] = uint32_t(v >> 32);
        return true;
    }
    default:  // smul<x><y>
        r[hi] = uint32_t(Half(r[rm], x) * Half(r[rs], y));
        return true;
    }
}

// the media space: parallel additions, pack, saturate, extend, reverse, select, the dual multiplies and usad8
bool Media(Cpu& s, uint32_t op) {
    Context* c = s.c;
    uint32_t* r = s.r;
    const uint32_t op1 = (op >> 20) & 7, op2 = (op >> 5) & 7;
    const uint32_t rn = (op >> 16) & 0xF, rd = (op >> 12) & 0xF, rs = (op >> 8) & 0xF, rm = op & 0xF;
    switch ((op >> 23) & 3) {
    case 0: {
        if ((op1 & 3) == 0 || (op2 > 3 && op2 != 4 && op2 != 7)) return Undefined(s);
        r[rd] = Parallel(c, op1, op2, r[rn], r[rm]);
        return true;
    }
    case 1: {
        if ((op1 & 2) && !(op2 & 1)) {  // ssat (op1 01x), usat (11x): bit 20 is the width's lowest bit
            uint8_t unused = 0;
            const int64_t v = int32_t(ShiftImm(c, r[rm], (op >> 5) & 2, (op >> 7) & 31, &unused));
            bool sat = false;
            const uint32_t width = (op >> 16) & 0x1F;
            const uint32_t out = uint32_t(op1 & 4 ? SatUnsigned(v, width, &sat) : SatSigned(v, width + 1, &sat));
            if (sat) c->q = 1;
            r[rd] = out;
            return true;
        }
        if (op1 == 0 && !(op2 & 1)) {  // pkhbt, pkhtb
            uint8_t unused = 0;
            const uint32_t shift = (op >> 7) & 31;
            if (op2 & 2) r[rd] = (r[rn] & 0xFFFF0000u) | (ShiftImm(c, r[rm], 2, shift, &unused) & 0xFFFF);
            else r[rd] = (r[rn] & 0xFFFF) | ((r[rm] << shift) & 0xFFFF0000u);
            return true;
        }
        if (op1 == 0 && op2 == 5) {  // sel
            uint32_t out = 0;
            for (int i = 0; i < 4; i++) out |= ((c->ge >> i) & 1 ? r[rn] : r[rm]) & (0xFFu << (8 * i));
            r[rd] = out;
            return true;
        }
        if ((op1 == 2 || op1 == 6) && op2 == 1) {  // ssat16, usat16
            bool sat = false;
            const uint32_t width = (op >> 16) & 0xF;
            uint32_t out = 0;
            for (int i = 0; i < 2; i++) {
                const int64_t lane = int16_t(r[rm] >> (16 * i));
                const int64_t v = op1 == 6 ? SatUnsigned(lane, width, &sat) : SatSigned(lane, width + 1, &sat);
                out |= (uint32_t(v) & 0xFFFF) << (16 * i);
            }
            if (sat) c->q = 1;
            r[rd] = out;
            return true;
        }
        if (op2 == 3) {  // the extends, with an addition unless rn is r15
            const uint32_t v = Ror(r[rm], ((op >> 10) & 3) * 8);
            const bool add = rn != 15;
            switch (op1) {
            case 0: { const uint32_t e = (uint32_t(int8_t(v)) & 0xFFFF) | uint32_t(int8_t(v >> 16)) << 16; r[rd] = add ? AddHalves(r[rn], e) : e; return true; }
            case 2: r[rd] = uint32_t(int8_t(v)) + (add ? r[rn] : 0); return true;
            case 3: r[rd] = uint32_t(int16_t(v)) + (add ? r[rn] : 0); return true;
            case 4: { const uint32_t e = v & 0x00FF00FFu; r[rd] = add ? AddHalves(r[rn], e) : e; return true; }
            case 6: r[rd] = (v & 0xFF) + (add ? r[rn] : 0); return true;
            case 7: r[rd] = (v & 0xFFFF) + (add ? r[rn] : 0); return true;
            default: return Undefined(s);
            }
        }
        if (op1 == 3 && op2 == 1) { r[rd] = Bswap(r[rm]); return true; }                                         // rev
        if (op1 == 3 && op2 == 5) { r[rd] = ((r[rm] >> 8) & 0x00FF00FFu) | ((r[rm] << 8) & 0xFF00FF00u); return true; }  // rev16
        if (op1 == 7 && op2 == 5) { r[rd] = uint32_t(int16_t(uint16_t((r[rm] & 0xFF) << 8 | ((r[rm] >> 8) & 0xFF)))); return true; }  // revsh
        return Undefined(s);
    }
    case 2: {
        const bool cross = op2 & 1, sub = op2 & 2;
        const uint32_t m = cross ? Ror(r[rs], 16) : r[rs];
        const int64_t p1 = Half(r[rm], false) * Half(m, false), p2 = Half(r[rm], true) * Half(m, true);
        const uint32_t hi = rn, lo = rd;  // rd is bits 19:16, the accumulator bits 15:12
        if (op1 == 0 && !(op2 & 4)) {  // smlad, smlsd, smuad, smusd
            int64_t v = sub ? p1 - p2 : p1 + p2;
            if (lo != 15) v += int32_t(r[lo]);
            r[hi] = Accumulate(c, v);
            return true;
        }
        if (op1 == 4 && !(op2 & 4)) {  // smlald, smlsld
            const uint64_t v = (uint64_t(r[hi]) << 32 | r[lo]) + uint64_t(sub ? p1 - p2 : p1 + p2);
            r[lo] = uint32_t(v);
            r[hi] = uint32_t(v >> 32);
            return true;
        }
        if (op1 == 5 && (op2 & 6) != 2 && (op2 & 6) != 4) {  // smmla, smmls, smmul, with bit 5 rounding
            const uint64_t product = uint64_t(int64_t(int32_t(r[rm])) * int32_t(r[rs]));
            uint64_t v = uint64_t(lo != 15 ? r[lo] : 0) << 32;
            v = (op2 & 6) == 6 ? v - product : v + product;
            if (op2 & 1) v += 0x80000000u;
            r[hi] = uint32_t(v >> 32);
            return true;
        }
        return Undefined(s);
    }
    default:
        if (op1 == 0 && op2 == 0) {  // usad8, usada8
            uint32_t sum = 0;
            for (int i = 0; i < 4; i++) {
                const int32_t x = (r[rm] >> (8 * i)) & 0xFF, y = (r[rs] >> (8 * i)) & 0xFF;
                sum += uint32_t(x > y ? x - y : y - x);
            }
            r[rn] = sum + (rd != 15 ? r[rd] : 0);
            return true;
        }
        return Undefined(s);
    }
}

bool Svc(Cpu& s, uint32_t number) {
    s.c->svc = number;
    s.c->exit = EXIT_SVC;
    return true;
}

bool Unconditional(Cpu& s, uint32_t op) {
    if ((op & 0xFE000000u) == 0xFA000000u) {  // blx to Thumb
        const uint32_t offset = uint32_t(int32_t(op << 8) >> 6) | ((op >> 23) & 2);
        s.r[14] = s.pc + 4;
        s.c->thumb = 1;
        Branch(s, s.r[15] + offset);
        return true;
    }
    if ((op & 0xFFF000F0u) == 0xF5700010u) { s.c->exclusive = 0; return true; }  // clrex
    if ((op & 0xFFF00000u) == 0xF1000000u) return true;                          // cps, setend
    switch ((op >> 25) & 7) {
    case 2: case 3: return true;  // pld and the barriers
    case 6: case 7: return Coprocessor(s, op);
    default: return Undefined(s);
    }
}

bool Arm(Cpu& s, uint32_t op) {
    const uint32_t cond = op >> 28;
    if (cond == 0xF) return Unconditional(s, op);
    if (!Passed(s.c, cond)) return true;
    switch ((op >> 25) & 7) {
    case 0:
        if ((op & 0x90) == 0x90) {
            if ((op >> 5) & 3) return ExtraTransfer(s, op);
            if (op & (1u << 24)) return Synchronization(s, op);
            return Multiply(s, op);
        }
        if (((op >> 23) & 3) == 2 && !(op & (1u << 20))) return Miscellaneous(s, op);
        return DataProcessing(s, op);
    case 1:
        if (((op >> 23) & 3) == 2 && !(op & (1u << 20))) {
            if (!(op & (1u << 21))) return Undefined(s);
            // msr with an immediate; with no fields it is nop, yield, wfe, wfi or sev, nothing here
            const uint32_t v = Ror(op & 0xFF, ((op >> 8) & 0xF) * 2);
            Context* c = s.c;
            if (op & (1u << 22)) return true;
            if (op & (1u << 19)) { c->n = v >> 31; c->z = (v >> 30) & 1; c->c = (v >> 29) & 1; c->v = (v >> 28) & 1; c->q = (v >> 27) & 1; }
            if (op & (1u << 18)) c->ge = (v >> 16) & 0xF;
            return true;
        }
        return DataProcessing(s, op);
    case 2: return SingleTransfer(s, op);
    case 3:
        if (op & 0x10) {
            if ((op & 0x0FF000F0u) == 0x07F000F0u) return Undefined(s);  // udf
            return Media(s, op);
        }
        return SingleTransfer(s, op);
    case 4: return BlockTransfer(s, op);
    case 5: {
        if (op & (1u << 24)) s.r[14] = s.pc + 4;
        Branch(s, s.r[15] + uint32_t(int32_t(op << 8) >> 6));
        return true;
    }
    case 6: return Coprocessor(s, op);
    default:
        if (op & (1u << 24)) return Svc(s, op & 0x00FFFFFF);
        return Coprocessor(s, op);
    }
}

// -- Thumb --------------------------------------------------------------------------------------------------------

bool Thumb(Cpu& s, uint32_t op) {
    Context* c = s.c;
    uint32_t* r = s.r;
    const uint32_t lo = op & 7, mid = (op >> 3) & 7, hi8 = (op >> 8) & 7;
    switch (op >> 11) {
    case 0: case 1: case 2: {  // lsl, lsr, asr by an immediate
        uint8_t carry = c->c;
        r[lo] = ShiftImm(c, r[mid], op >> 11, (op >> 6) & 31, &carry);
        SetNZ(c, r[lo]);
        c->c = carry;
        return true;
    }
    case 3: {  // add, sub with a register or a 3-bit immediate
        const uint32_t b = (op & (1u << 10)) ? (op >> 6) & 7 : r[(op >> 6) & 7];
        r[lo] = (op & (1u << 9)) ? AddCarry(r[mid], ~b, 1, &c->c, &c->v) : AddCarry(r[mid], b, 0, &c->c, &c->v);
        SetNZ(c, r[lo]);
        return true;
    }
    case 4: case 5: case 6: case 7: {  // mov, cmp, add, sub with an 8-bit immediate
        const uint32_t imm = op & 0xFF;
        uint32_t v;
        switch ((op >> 11) & 3) {
        case 0: v = imm; r[hi8] = v; break;
        case 1: v = AddCarry(r[hi8], ~imm, 1, &c->c, &c->v); break;
        case 2: v = AddCarry(r[hi8], imm, 0, &c->c, &c->v); r[hi8] = v; break;
        default: v = AddCarry(r[hi8], ~imm, 1, &c->c, &c->v); r[hi8] = v; break;
        }
        SetNZ(c, v);
        return true;
    }
    case 8:
        if (!(op & (1u << 10))) {  // the register operations, all setting flags
            const uint32_t a = r[lo], b = r[mid];
            uint32_t v = 0;
            bool write = true;
            switch ((op >> 6) & 0xF) {
            case 0x0: v = a & b; break;
            case 0x1: v = a ^ b; break;
            case 0x2: v = ShiftReg(a, 0, b, &c->c); break;
            case 0x3: v = ShiftReg(a, 1, b, &c->c); break;
            case 0x4: v = ShiftReg(a, 2, b, &c->c); break;
            case 0x5: v = AddCarry(a, b, c->c, &c->c, &c->v); break;
            case 0x6: v = AddCarry(a, ~b, c->c, &c->c, &c->v); break;
            case 0x7: v = ShiftReg(a, 3, b, &c->c); break;
            case 0x8: v = a & b; write = false; break;
            case 0x9: v = AddCarry(0, ~b, 1, &c->c, &c->v); break;
            case 0xA: v = AddCarry(a, ~b, 1, &c->c, &c->v); write = false; break;
            case 0xB: v = AddCarry(a, b, 0, &c->c, &c->v); write = false; break;
            case 0xC: v = a | b; break;
            case 0xD: v = a * b; break;
            case 0xE: v = a & ~b; break;
            default: v = ~b; break;
            }
            if (write) r[lo] = v;
            SetNZ(c, v);
            return true;
        } else {  // add, cmp, mov on any register, bx, blx
            const uint32_t rd = ((op >> 4) & 8) | lo, rm = (op >> 3) & 0xF;
            switch ((op >> 8) & 3) {
            case 0: SetReg(s, rd, r[rd] + r[rm]); return true;
            case 1: SetNZ(c, AddCarry(r[rd], ~r[rm], 1, &c->c, &c->v)); return true;
            case 2: SetReg(s, rd, r[rm]); return true;
            default: {
                const uint32_t to = r[rm];
                if (op & 0x80) r[14] = (s.pc + 2) | 1;
                BranchExchange(s, to);
                return true;
            }
            }
        }
    case 9:  // ldr from the literal pool
        r[hi8] = Read32(c, (r[15] & ~3u) + (op & 0xFF) * 4);
        return true;
    case 10: case 11: {  // loads and stores with a register offset
        const uint32_t address = r[mid] + r[(op >> 6) & 7];
        switch ((op >> 9) & 7) {
        case 0: Write32(c, address, r[lo]); break;
        case 1: Write16(c, address, uint16_t(r[lo])); break;
        case 2: Write8(c, address, uint8_t(r[lo])); break;
        case 3: r[lo] = uint32_t(int8_t(Read8(c, address))); break;
        case 4: r[lo] = Read32(c, address); break;
        case 5: r[lo] = Read16(c, address); break;
        case 6: r[lo] = Read8(c, address); break;
        default: r[lo] = uint32_t(int16_t(Read16(c, address))); break;
        }
        return true;
    }
    case 12: case 13: case 14: case 15: {  // ldr, str, ldrb, strb with an immediate
        const bool byte = op & (1u << 12), load = op & (1u << 11);
        const uint32_t imm = (op >> 6) & 31, address = r[mid] + (byte ? imm : imm * 4);
        if (load) r[lo] = byte ? Read8(c, address) : Read32(c, address);
        else if (byte) Write8(c, address, uint8_t(r[lo]));
        else Write32(c, address, r[lo]);
        return true;
    }
    case 16: case 17: {  // ldrh, strh with an immediate
        const uint32_t address = r[mid] + ((op >> 6) & 31) * 2;
        if (op & (1u << 11)) r[lo] = Read16(c, address);
        else Write16(c, address, uint16_t(r[lo]));
        return true;
    }
    case 18: case 19: {  // ldr, str relative to sp
        const uint32_t address = r[13] + (op & 0xFF) * 4;
        if (op & (1u << 11)) r[hi8] = Read32(c, address);
        else Write32(c, address, r[hi8]);
        return true;
    }
    case 20: case 21:  // add rd, pc / sp, #imm
        r[hi8] = ((op & (1u << 11)) ? r[13] : r[15] & ~3u) + (op & 0xFF) * 4;
        return true;
    case 22: case 23:
        switch ((op >> 8) & 0xF) {
        case 0x0:  // add / sub sp, #imm
            r[13] = (op & 0x80) ? r[13] - (op & 0x7F) * 4 : r[13] + (op & 0x7F) * 4;
            return true;
        case 0x2:  // sxth, sxtb, uxth, uxtb
            switch ((op >> 6) & 3) {
            case 0: r[lo] = uint32_t(int16_t(r[mid])); break;
            case 1: r[lo] = uint32_t(int8_t(r[mid])); break;
            case 2: r[lo] = r[mid] & 0xFFFF; break;
            default: r[lo] = r[mid] & 0xFF; break;
            }
            return true;
        case 0x4: case 0x5: {  // push
            const uint32_t list = (op & 0xFF) | ((op & 0x100) ? 1u << 14 : 0);
            if (!list) return Undefined(s);
            uint32_t address = r[13] - 4 * Count(list);
            r[13] = address;
            for (uint32_t i = 0; i < 15; i++)
                if (list & (1u << i)) { Write32(c, address, r[i]); address += 4; }
            return true;
        }
        case 0x6:
            if ((op & 0xFFE0) == 0xB640 || (op & 0xFFE0) == 0xB660) return true;  // setend, cps
            return Undefined(s);
        case 0xA:
            switch ((op >> 6) & 3) {
            case 0: r[lo] = Bswap(r[mid]); return true;
            case 1: r[lo] = ((r[mid] >> 8) & 0x00FF00FFu) | ((r[mid] << 8) & 0xFF00FF00u); return true;
            case 3: r[lo] = uint32_t(int16_t(uint16_t((r[mid] & 0xFF) << 8 | ((r[mid] >> 8) & 0xFF)))); return true;
            default: return Undefined(s);
            }
        case 0xC: case 0xD: {  // pop, r15 changing state by bit 0
            const uint32_t list = (op & 0xFF) | ((op & 0x100) ? 0x8000u : 0);
            if (!list) return Undefined(s);
            uint32_t address = r[13];
            uint32_t v[16];
            for (uint32_t i = 0; i < 16; i++)
                if (list & (1u << i)) { v[i] = Read32(c, address); address += 4; }
            r[13] = address;
            for (uint32_t i = 0; i < 8; i++)
                if (list & (1u << i)) r[i] = v[i];
            if (list & 0x8000) BranchExchange(s, v[15]);
            return true;
        }
        case 0xE: return Fail(s, "breakpoint");
        default: return Undefined(s);
        }
    case 24: case 25: {  // stmia, ldmia
        const uint32_t list = op & 0xFF;
        if (!list) return Undefined(s);
        uint32_t address = r[hi8];
        if (op & (1u << 11)) {
            uint32_t v[8];
            for (uint32_t i = 0; i < 8; i++)
                if (list & (1u << i)) { v[i] = Read32(c, address); address += 4; }
            if (!(list & (1u << hi8))) r[hi8] = address;
            for (uint32_t i = 0; i < 8; i++)
                if (list & (1u << i)) r[i] = v[i];
        } else {
            for (uint32_t i = 0; i < 8; i++)
                if (list & (1u << i)) { Write32(c, address, r[i]); address += 4; }
            r[hi8] = address;
        }
        return true;
    }
    case 26: case 27: {
        const uint32_t cond = (op >> 8) & 0xF;
        if (cond == 0xF) return Svc(s, op & 0xFF);
        if (cond == 0xE) return Undefined(s);
        if (Passed(c, cond)) Branch(s, r[15] + uint32_t(int32_t(int8_t(op & 0xFF)) * 2));
        return true;
    }
    case 28:  // b
        Branch(s, r[15] + uint32_t(int32_t(op << 21) >> 20));
        return true;
    case 29: {  // the second half of blx: to ARM
        if (op & 1) return Undefined(s);
        const uint32_t to = r[14] + (op & 0x7FF) * 2;
        r[14] = (s.pc + 2) | 1;
        c->thumb = 0;
        Branch(s, to);
        return true;
    }
    case 30:  // the first half of bl / blx
        r[14] = r[15] + uint32_t(int32_t(op << 21) >> 9);
        return true;
    default: {  // the second half of bl
        const uint32_t to = r[14] + (op & 0x7FF) * 2;
        r[14] = (s.pc + 2) | 1;
        Branch(s, to);
        return true;
    }
    }
}

} // namespace

bool InterpretOne(Context* c, std::string* err) {
    Cpu s{c, c->r, c->r[15], 0, err};
    const uint8_t* page = c->read_pages[s.pc >> 12];
    if (!page) {
        char b[96];
        std::snprintf(b, sizeof b, "branch to unmapped 0x%08X%s (lr 0x%08X)", s.pc, c->thumb ? " (Thumb)" : "", c->r[14]);
        *err = b;
        return false;
    }
    bool ok;
    if (c->thumb) {
        uint16_t op;
        std::memcpy(&op, page + (s.pc & 0xFFE), 2);
        s.op = op;
        c->r[15] = s.pc + 4;
        ok = Thumb(s, op);
        if (!s.branched) c->r[15] = s.pc + 2;
    } else {
        uint32_t op;
        std::memcpy(&op, page + (s.pc & 0xFFC), 4);
        s.op = op;
        c->r[15] = s.pc + 8;
        ok = Arm(s, op);
        if (!s.branched) c->r[15] = s.pc + 4;
    }
    if (!ok) c->r[15] = s.pc;
    return ok;
}

} // namespace personarm::ctr
