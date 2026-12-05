#include "audio/spu_emulator.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace personarm {

// psx-spx "SPU ADPCM Samples": filter 0..4 positive/negative coefficient tables (/64).
static const int32_t ADPCM_POS[5] = { 0, 60, 115,  98, 122 };
static const int32_t ADPCM_NEG[5] = { 0,  0, -52, -55, -60 };

// PS1 SPU Gaussian interpolation table, verbatim from nocash psx-spx "SPU Pitch Counter / 4-Point Gaussian Interpolation".
static const std::array<int16_t, 512> kGauss = {
    -0x0001, -0x0001, -0x0001, -0x0001, -0x0001, -0x0001, -0x0001, -0x0001,
    -0x0001, -0x0001, -0x0001, -0x0001, -0x0001, -0x0001, -0x0001, -0x0001,
     0x0000,  0x0000,  0x0000,  0x0000,  0x0000,  0x0000,  0x0000,  0x0001,
     0x0001,  0x0001,  0x0001,  0x0002,  0x0002,  0x0002,  0x0003,  0x0003,
     0x0003,  0x0004,  0x0004,  0x0005,  0x0005,  0x0006,  0x0007,  0x0007,
     0x0008,  0x0009,  0x0009,  0x000A,  0x000B,  0x000C,  0x000D,  0x000E,
     0x000F,  0x0010,  0x0011,  0x0012,  0x0013,  0x0015,  0x0016,  0x0018,
     0x0019,  0x001B,  0x001C,  0x001E,  0x0020,  0x0021,  0x0023,  0x0025,
     0x0027,  0x0029,  0x002C,  0x002E,  0x0030,  0x0033,  0x0035,  0x0038,
     0x003A,  0x003D,  0x0040,  0x0043,  0x0046,  0x0049,  0x004D,  0x0050,
     0x0054,  0x0057,  0x005B,  0x005F,  0x0063,  0x0067,  0x006B,  0x006F,
     0x0074,  0x0078,  0x007D,  0x0082,  0x0087,  0x008C,  0x0091,  0x0096,
     0x009C,  0x00A1,  0x00A7,  0x00AD,  0x00B3,  0x00BA,  0x00C0,  0x00C7,
     0x00CD,  0x00D4,  0x00DB,  0x00E3,  0x00EA,  0x00F2,  0x00FA,  0x0101,
     0x010A,  0x0112,  0x011B,  0x0123,  0x012C,  0x0135,  0x013F,  0x0148,
     0x0152,  0x015C,  0x0166,  0x0171,  0x017B,  0x0186,  0x0191,  0x019C,
     0x01A8,  0x01B4,  0x01C0,  0x01CC,  0x01D9,  0x01E5,  0x01F2,  0x0200,
     0x020D,  0x021B,  0x0229,  0x0237,  0x0246,  0x0255,  0x0264,  0x0273,
     0x0283,  0x0293,  0x02A3,  0x02B4,  0x02C4,  0x02D6,  0x02E7,  0x02F9,
     0x030B,  0x031D,  0x0330,  0x0343,  0x0356,  0x036A,  0x037E,  0x0392,
     0x03A7,  0x03BC,  0x03D1,  0x03E7,  0x03FC,  0x0413,  0x042A,  0x0441,
     0x0458,  0x0470,  0x0488,  0x04A0,  0x04B9,  0x04D2,  0x04EC,  0x0506,
     0x0520,  0x053B,  0x0556,  0x0572,  0x058E,  0x05AA,  0x05C7,  0x05E4,
     0x0601,  0x061F,  0x063E,  0x065C,  0x067C,  0x069B,  0x06BB,  0x06DC,
     0x06FD,  0x071E,  0x0740,  0x0762,  0x0784,  0x07A7,  0x07CB,  0x07EF,
     0x0813,  0x0838,  0x085D,  0x0883,  0x08A9,  0x08D0,  0x08F7,  0x091E,
     0x0946,  0x096F,  0x0998,  0x09C1,  0x09EB,  0x0A16,  0x0A40,  0x0A6C,
     0x0A98,  0x0AC4,  0x0AF1,  0x0B1E,  0x0B4C,  0x0B7A,  0x0BA9,  0x0BD8,
     0x0C07,  0x0C38,  0x0C68,  0x0C99,  0x0CCB,  0x0CFD,  0x0D30,  0x0D63,
     0x0D97,  0x0DCB,  0x0E00,  0x0E35,  0x0E6B,  0x0EA1,  0x0ED7,  0x0F0F,
     0x0F46,  0x0F7F,  0x0FB7,  0x0FF1,  0x102A,  0x1065,  0x109F,  0x10DB,
     0x1116,  0x1153,  0x118F,  0x11CD,  0x120B,  0x1249,  0x1288,  0x12C7,
     0x1307,  0x1347,  0x1388,  0x13C9,  0x140B,  0x144D,  0x1490,  0x14D4,
     0x1517,  0x155C,  0x15A0,  0x15E6,  0x162C,  0x1672,  0x16B9,  0x1700,
     0x1747,  0x1790,  0x17D8,  0x1821,  0x186B,  0x18B5,  0x1900,  0x194B,
     0x1996,  0x19E2,  0x1A2E,  0x1A7B,  0x1AC8,  0x1B16,  0x1B64,  0x1BB3,
     0x1C02,  0x1C51,  0x1CA1,  0x1CF1,  0x1D42,  0x1D93,  0x1DE5,  0x1E37,
     0x1E89,  0x1EDC,  0x1F2F,  0x1F82,  0x1FD6,  0x202A,  0x207F,  0x20D4,
     0x2129,  0x217F,  0x21D5,  0x222C,  0x2282,  0x22DA,  0x2331,  0x2389,
     0x23E1,  0x2439,  0x2492,  0x24EB,  0x2545,  0x259E,  0x25F8,  0x2653,
     0x26AD,  0x2708,  0x2763,  0x27BE,  0x281A,  0x2876,  0x28D2,  0x292E,
     0x298B,  0x29E7,  0x2A44,  0x2AA1,  0x2AFF,  0x2B5C,  0x2BBA,  0x2C18,
     0x2C76,  0x2CD4,  0x2D33,  0x2D91,  0x2DF0,  0x2E4F,  0x2EAE,  0x2F0D,
     0x2F6C,  0x2FCC,  0x302B,  0x308B,  0x30EA,  0x314A,  0x31AA,  0x3209,
     0x3269,  0x32C9,  0x3329,  0x3389,  0x33E9,  0x3449,  0x34A9,  0x3509,
     0x3569,  0x35C9,  0x3629,  0x3689,  0x36E8,  0x3748,  0x37A8,  0x3807,
     0x3867,  0x38C6,  0x3926,  0x3985,  0x39E4,  0x3A43,  0x3AA2,  0x3B00,
     0x3B5F,  0x3BBD,  0x3C1B,  0x3C79,  0x3CD7,  0x3D35,  0x3D92,  0x3DEF,
     0x3E4C,  0x3EA9,  0x3F05,  0x3F62,  0x3FBD,  0x4019,  0x4074,  0x40D0,
     0x412A,  0x4185,  0x41DF,  0x4239,  0x4292,  0x42EB,  0x4344,  0x439C,
     0x43F4,  0x444C,  0x44A3,  0x44FA,  0x4550,  0x45A6,  0x45FC,  0x4651,
     0x46A6,  0x46FA,  0x474E,  0x47A1,  0x47F4,  0x4846,  0x4898,  0x48E9,
     0x493A,  0x498A,  0x49D9,  0x4A29,  0x4A77,  0x4AC5,  0x4B13,  0x4B5F,
     0x4BAC,  0x4BF7,  0x4C42,  0x4C8D,  0x4CD7,  0x4D20,  0x4D68,  0x4DB0,
     0x4DF7,  0x4E3E,  0x4E84,  0x4EC9,  0x4F0E,  0x4F52,  0x4F95,  0x4FD7,
     0x5019,  0x505A,  0x509A,  0x50DA,  0x5118,  0x5156,  0x5194,  0x51D0,
     0x520C,  0x5247,  0x5281,  0x52BA,  0x52F3,  0x532A,  0x5361,  0x5397,
     0x53CC,  0x5401,  0x5434,  0x5467,  0x5499,  0x54CA,  0x54FA,  0x5529,
     0x5558,  0x5585,  0x55B2,  0x55DE,  0x5609,  0x5632,  0x565B,  0x5684,
     0x56AB,  0x56D1,  0x56F6,  0x571B,  0x573E,  0x5761,  0x5782,  0x57A3,
     0x57C3,  0x57E2,  0x57FF,  0x581C,  0x5838,  0x5853,  0x586D,  0x5886,
     0x589E,  0x58B5,  0x58CB,  0x58E0,  0x58F4,  0x5907,  0x5919,  0x592A,
     0x593A,  0x5949,  0x5958,  0x5965,  0x5971,  0x597C,  0x5986,  0x598F,
     0x5997,  0x599E,  0x59A4,  0x59A9,  0x59AD,  0x59B0,  0x59B2,  0x59B3,
};
static const std::array<int16_t, 512>& GaussTable() { return kGauss; }
const std::array<int16_t, 512>& SpuGaussTable() { return GaussTable(); }

static inline int16_t Clamp16(int32_t v) { return (int16_t)std::min(32767, std::max(-32768, v)); }
static inline int16_t DecodeVol(uint16_t reg, int16_t previous) {
    // shortcut: sweep mode (bit15) not emulated, previous effective volume is kept.
    return (reg & 0x8000) ? previous : (int16_t)(uint16_t)(reg << 1);
}

SpuEmulator::SpuEmulator() {
    m_spu_ram.resize(SPU_RAM_SIZE, 0);
    Reset();
}

void SpuEmulator::Reset() {
    std::fill(m_spu_ram.begin(), m_spu_ram.end(), 0);
    for (auto& v : m_voices) {
        v = SpuVoice{};
        v.vol_left_reg = v.vol_right_reg = 0x3FFF;
        v.volume_left = v.volume_right = 0x7FFE;
    }
    m_glob.fill(0);
    m_main_l = m_main_r = 0x7FFE;
    m_glob[0] = m_glob[1] = 0x3FFF;
    m_endx = 0; m_transfer_addr = 0;
    // shortcut: real power-on SPUCNT is 0 (disabled/muted) and the BIOS enables it; the engine
    // does not route SPU writes yet, so default to enabled+unmuted.
    m_spucnt = 0xC000;
    m_rev_cur = 0; m_rev_phase = false; m_rev_out_l = m_rev_out_r = 0;
    m_cycle_acc = 0; m_out.clear(); m_cd_fifo.clear();
}

uint8_t SpuEmulator::ReadRam(uint32_t a) const { return m_spu_ram[a & (SPU_RAM_SIZE - 1)]; }
void SpuEmulator::WriteRam(uint32_t a, uint8_t b) { m_spu_ram[a & (SPU_RAM_SIZE - 1)] = b; }

void SpuEmulator::UploadToRam(uint32_t dst, const uint8_t* data, size_t size) {
    if (!data || size == 0) return;
    dst &= (SPU_RAM_SIZE - 1);
    std::memcpy(m_spu_ram.data() + dst, data, std::min<size_t>(size, SPU_RAM_SIZE - dst));
}

void SpuEmulator::DmaWrite(const uint8_t* data, size_t size) {
    for (size_t i = 0; data && i < size; ++i) WriteRam(m_transfer_addr++, data[i]);
    m_transfer_addr &= (SPU_RAM_SIZE - 1);
}

void SpuEmulator::DmaRead(uint8_t* out, size_t size) {
    for (size_t i = 0; out && i < size; ++i) out[i] = ReadRam(m_transfer_addr++);
    m_transfer_addr &= (SPU_RAM_SIZE - 1);
}

void SpuEmulator::KeyOn(uint32_t mask) {
    for (uint32_t i = 0; i < SPU_NUM_VOICES; ++i) {
        if (!(mask & (1u << i))) continue;
        auto& v = m_voices[i];
        v.current_address = v.start_address;
        v.loop_address = v.start_address; // psx-spx: KON copies start address to repeat address
        v.hist1 = v.hist2 = 0;
        v.interp.fill(0);
        v.pitch_counter = 0;
        v.adsr_level = 0; v.adsr_counter = 0;
        v.adsr_phase = AdsrPhase::Attack;
        v.sample_index = 28; v.block_valid = false;
        m_endx &= ~(1u << i);
    }
}

void SpuEmulator::KeyOff(uint32_t mask) {
    for (uint32_t i = 0; i < SPU_NUM_VOICES; ++i)
        if ((mask & (1u << i)) && m_voices[i].adsr_phase != AdsrPhase::Off)
            m_voices[i].adsr_phase = AdsrPhase::Release;
}

void SpuEmulator::SetVoicePitch(uint32_t v, uint16_t p) { if (v < SPU_NUM_VOICES) m_voices[v].sample_rate_pitch = p; }
void SpuEmulator::SetVoiceVolume(uint32_t v, int16_t l, int16_t r) {
    if (v >= SPU_NUM_VOICES) return;
    auto& s = m_voices[v];
    s.vol_left_reg = (uint16_t)l; s.vol_right_reg = (uint16_t)r;
    s.volume_left = DecodeVol(s.vol_left_reg, s.volume_left);
    s.volume_right = DecodeVol(s.vol_right_reg, s.volume_right);
}
void SpuEmulator::SetVoiceStartAddress(uint32_t v, uint32_t a) { if (v < SPU_NUM_VOICES) m_voices[v].start_address = a & (SPU_RAM_SIZE - 1) & ~7u; }
void SpuEmulator::SetMasterVolume(int16_t l, int16_t r) {
    m_glob[0] = (uint16_t)l; m_glob[1] = (uint16_t)r;
    m_main_l = DecodeVol(m_glob[0], m_main_l);
    m_main_r = DecodeVol(m_glob[1], m_main_r);
}

uint32_t SpuEmulator::GetActiveVoiceMask() const {
    uint32_t m = 0;
    for (uint32_t i = 0; i < SPU_NUM_VOICES; ++i)
        if (m_voices[i].adsr_phase != AdsrPhase::Off) m |= 1u << i;
    return m;
}

// psx-spx "SPU Voice Registers" (0x1F801C00 + n*0x10) and "SPU Control Registers" (0x1D80..).
void SpuEmulator::Write16(uint32_t addr, uint16_t val) {
    uint32_t off = (addr >= SPU_REG_BASE ? addr - SPU_REG_BASE : addr) & 0x1FE;
    if (off < 0x180) {
        auto& v = m_voices[off >> 4];
        switch (off & 0xF) {
            case 0x0: v.vol_left_reg = val;  v.volume_left  = DecodeVol(val, v.volume_left);  break;
            case 0x2: v.vol_right_reg = val; v.volume_right = DecodeVol(val, v.volume_right); break;
            case 0x4: v.sample_rate_pitch = val; break;
            case 0x6: v.start_address = ((uint32_t)val << 3) & (SPU_RAM_SIZE - 1); break;
            case 0x8: v.adsr1 = val; break;
            case 0xA: v.adsr2 = val; break;
            case 0xC: v.adsr_level = val & 0x7FFF; break;
            case 0xE: v.loop_address = ((uint32_t)val << 3) & (SPU_RAM_SIZE - 1); break;
        }
        return;
    }
    m_glob[(off - 0x180) >> 1] = val;
    switch (off) {
        case 0x180: m_main_l = DecodeVol(val, m_main_l); break;
        case 0x182: m_main_r = DecodeVol(val, m_main_r); break;
        case 0x188: KeyOn(val); break;
        case 0x18A: KeyOn((uint32_t)(val & 0xFF) << 16); break;
        case 0x18C: KeyOff(val); break;
        case 0x18E: KeyOff((uint32_t)(val & 0xFF) << 16); break;
        case 0x1A2: m_rev_cur = ((uint32_t)val << 3) & (SPU_RAM_SIZE - 1); break;
        case 0x1A6: m_transfer_addr = ((uint32_t)val << 3) & (SPU_RAM_SIZE - 1); break;
        case 0x1A8: // manual FIFO write
            WriteRam(m_transfer_addr, val & 0xFF); WriteRam(m_transfer_addr + 1, val >> 8);
            m_transfer_addr = (m_transfer_addr + 2) & (SPU_RAM_SIZE - 1); break;
        case 0x1AA: m_spucnt = val; break;
    }
}

uint16_t SpuEmulator::Read16(uint32_t addr) const {
    uint32_t off = (addr >= SPU_REG_BASE ? addr - SPU_REG_BASE : addr) & 0x1FE;
    if (off < 0x180) {
        const auto& v = m_voices[off >> 4];
        switch (off & 0xF) {
            case 0x0: return v.vol_left_reg;
            case 0x2: return v.vol_right_reg;
            case 0x4: return v.sample_rate_pitch;
            case 0x6: return (uint16_t)(v.start_address >> 3);
            case 0x8: return v.adsr1;
            case 0xA: return v.adsr2;
            case 0xC: return v.adsr_level;
            case 0xE: return (uint16_t)(v.loop_address >> 3);
        }
        return 0;
    }
    switch (off) {
        case 0x19C: return (uint16_t)(m_endx & 0xFFFF);
        case 0x19E: return (uint16_t)(m_endx >> 16);
        case 0x1A6: return (uint16_t)(m_transfer_addr >> 3);
        case 0x1AE: { // SPUSTAT: bits 0-5 mirror SPUCNT; 7 = SPUCNT.5, 8/9 = DMA write/read request.
            // Transfers complete instantly, so bit 10 (busy) stays 0. IRQ9 / capture-half bits not modelled.
            const uint16_t mode = (m_spucnt >> 4) & 3;
            return (uint16_t)((m_spucnt & 0x3F) | ((m_spucnt & 0x20) << 2) | (mode == 2 ? 0x100 : 0) | (mode == 3 ? 0x200 : 0));
        }
        case 0x1B8: return (uint16_t)m_main_l;
        case 0x1BA: return (uint16_t)m_main_r;
    }
    return m_glob[(off - 0x180) >> 1];
}

// psx-spx "SPU ADPCM Samples".
void SpuEmulator::DecodeBlock(SpuVoice& v) {
    uint32_t a = v.current_address & (SPU_RAM_SIZE - 1);
    const uint8_t* b = &m_spu_ram[a & ~15u];
    uint32_t base = a & ~15u;
    uint8_t shift = b[0] & 0xF, filter = (b[0] >> 4) & 7, flags = b[1];
    if (shift > 12) shift = 9; // unverified: shift 13..15 treated as 9 (as in other emulators)
    if (filter > 4) filter = 4; // unverified: filters 5..7 are undefined on hardware
    if (flags & 4) v.loop_address = base; // loop start
    for (int i = 0; i < 28; ++i) {
        int nib = (b[2 + (i >> 1)] >> ((i & 1) * 4)) & 0xF;
        int32_t s = (int16_t)(nib << 12) >> shift;
        s += (v.hist1 * ADPCM_POS[filter] + v.hist2 * ADPCM_NEG[filter] + 32) >> 6; // unverified: SAR vs /64
        int16_t o = Clamp16(s);
        v.hist2 = v.hist1; v.hist1 = o;
        v.block_samples[i] = o;
    }
    v.current_address = base;
    v.sample_index = 0; v.block_valid = true;
}

void SpuEmulator::PushSample(SpuVoice& v) {
    int idx = (int)(&v - m_voices.data());
    if (v.sample_index >= 28) {
        if (v.block_valid) {
            uint8_t flags = m_spu_ram[(v.current_address & ~15u) + 1];
            if (flags & 1) { // loop end
                m_endx |= 1u << idx;
                v.current_address = v.loop_address;
                if (!(flags & 2)) { // no repeat: voice is silenced
                    v.adsr_phase = AdsrPhase::Off; v.adsr_level = 0;
                }
            } else {
                v.current_address = (v.current_address + 16) & (SPU_RAM_SIZE - 1);
            }
        }
        if (v.adsr_phase == AdsrPhase::Off) { v.block_samples.fill(0); v.sample_index = 0; }
        else DecodeBlock(v);
    }
    v.interp = { v.interp[1], v.interp[2], v.interp[3], v.block_samples[v.sample_index++] };
}

// psx-spx "SPU ADSR Generator", cycles/step formulation.
void SpuEmulator::StepEnvelope(SpuVoice& v) {
    uint32_t shift, stepv; bool expo, dec;
    switch (v.adsr_phase) {
        case AdsrPhase::Attack:  shift = (v.adsr1 >> 10) & 31; stepv = (v.adsr1 >> 8) & 3; expo = v.adsr1 >> 15; dec = false; break;
        case AdsrPhase::Decay:   shift = (v.adsr1 >> 4) & 15;  stepv = 0; expo = true; dec = true; break;
        case AdsrPhase::Sustain: shift = (v.adsr2 >> 8) & 31;  stepv = (v.adsr2 >> 6) & 3; expo = v.adsr2 >> 15; dec = (v.adsr2 >> 14) & 1; break;
        case AdsrPhase::Release: shift = v.adsr2 & 31;         stepv = 0; expo = (v.adsr2 >> 5) & 1; dec = true; break;
        default: return;
    }
    if (shift == 31 && stepv == 3 && v.adsr_phase != AdsrPhase::Decay && v.adsr_phase != AdsrPhase::Release) return; // rate 0x7F never steps
    uint32_t cycles = 1u << (shift > 11 ? shift - 11 : 0);
    if (expo && !dec && v.adsr_level > 0x6000) cycles *= 4; // unverified: older "x4 above 6000h" formulation
    if (++v.adsr_counter < cycles) return;
    v.adsr_counter = 0;
    int32_t step = dec ? -8 + (int32_t)stepv : 7 - (int32_t)stepv;
    step *= 1 << (shift < 11 ? 11 - shift : 0);
    if (expo && dec) step = (step * (int32_t)v.adsr_level) >> 15;
    int32_t lvl = std::min(0x7FFF, std::max(0, (int32_t)v.adsr_level + step));
    v.adsr_level = (uint16_t)lvl;

    if (v.adsr_phase == AdsrPhase::Attack && lvl == 0x7FFF) v.adsr_phase = AdsrPhase::Decay, v.adsr_counter = 0;
    else if (v.adsr_phase == AdsrPhase::Decay && lvl <= (int32_t)(((v.adsr1 & 0xF) + 1) << 11)) v.adsr_phase = AdsrPhase::Sustain, v.adsr_counter = 0;
    else if (v.adsr_phase == AdsrPhase::Release && lvl == 0) v.adsr_phase = AdsrPhase::Off;
}

// psx-spx "SPU Reverb Formulas". Offsets are register*8 bytes, relative to the cursor, wrapping
// inside [mBASE, 0x80000).
uint32_t SpuEmulator::RevAddr(int32_t off) const {
    uint32_t base = ((uint32_t)G(0x1A2) << 3) & (SPU_RAM_SIZE - 1);
    uint32_t size = SPU_RAM_SIZE - base;
    int64_t rel = ((int64_t)m_rev_cur - base + off) % (int64_t)size;
    if (rel < 0) rel += size;
    return (uint32_t)((base + rel) & ~1u);
}
int32_t SpuEmulator::RevRead(int32_t off) const {
    uint32_t a = RevAddr(off);
    return (int16_t)(m_spu_ram[a] | (m_spu_ram[a + 1] << 8));
}
void SpuEmulator::RevWrite(int32_t off, int32_t v) {
    uint32_t a = RevAddr(off); int16_t s = Clamp16(v);
    m_spu_ram[a] = (uint8_t)s; m_spu_ram[a + 1] = (uint8_t)((uint16_t)s >> 8);
}

void SpuEmulator::ReverbTick(int32_t in_l, int32_t in_r) {
    auto R = [&](uint32_t reg) { return (int32_t)((uint32_t)G(reg) << 3); };
    auto V = [&](uint32_t reg) { return (int32_t)(int16_t)G(reg); };
    int32_t vIIR = V(0x1C4), vWALL = V(0x1CE);
    int32_t Lin = (in_l * V(0x1FC)) >> 15, Rin = (in_r * V(0x1FE)) >> 15;
    bool write = (m_spucnt & 0x80) != 0;
    auto reflect = [&](uint32_t m, uint32_t d, int32_t in) {
        int32_t prev = RevRead(R(m) - 2);
        int32_t nv = ((in + ((RevRead(R(d)) * vWALL) >> 15) - prev) * vIIR >> 15) + prev;
        if (write) RevWrite(R(m), nv);
    };
    reflect(0x1D4, 0x1E0, Lin);  // mLSAME <- dLSAME
    reflect(0x1D6, 0x1E2, Rin);  // mRSAME <- dRSAME
    reflect(0x1E4, 0x1F2, Lin);  // mLDIFF <- dRDIFF
    reflect(0x1E6, 0x1F0, Rin);  // mRDIFF <- dLDIFF

    auto side = [&](uint32_t c1, uint32_t c2, uint32_t c3, uint32_t c4, uint32_t a1, uint32_t a2) {
        int32_t o = (V(0x1C6) * RevRead(R(c1)) + V(0x1C8) * RevRead(R(c2)) +
                     V(0x1CA) * RevRead(R(c3)) + V(0x1CC) * RevRead(R(c4))) >> 15;
        int32_t dA1 = R(0x1C0), dA2 = R(0x1C2);
        o = Clamp16(o - ((V(0x1D0) * RevRead(R(a1) - dA1)) >> 15));
        if (write) RevWrite(R(a1), o);
        o = Clamp16(((o * V(0x1D0)) >> 15) + RevRead(R(a1) - dA1));
        o = Clamp16(o - ((V(0x1D2) * RevRead(R(a2) - dA2)) >> 15));
        if (write) RevWrite(R(a2), o);
        return Clamp16(((o * V(0x1D2)) >> 15) + RevRead(R(a2) - dA2));
    };
    int32_t lo = side(0x1D8, 0x1DC, 0x1E8, 0x1EC, 0x1F4, 0x1F8);
    int32_t ro = side(0x1DA, 0x1DE, 0x1EA, 0x1EE, 0x1F6, 0x1FA);
    m_rev_out_l = (lo * V(0x184)) >> 15;
    m_rev_out_r = (ro * V(0x186)) >> 15;

    uint32_t base = ((uint32_t)G(0x1A2) << 3) & (SPU_RAM_SIZE - 1);
    m_rev_cur += 2;
    if (m_rev_cur >= SPU_RAM_SIZE || m_rev_cur < base) m_rev_cur = base;
}

void SpuEmulator::GenerateSamples(std::vector<int16_t>& out, size_t num_frames) {
    out.assign(num_frames * 2, 0);
    for (size_t f = 0; f < num_frames; ++f) MixFrame(out[f * 2], out[f * 2 + 1]);
}

void SpuEmulator::Tick(uint32_t cycles) {
    m_cycle_acc += cycles;
    while (m_cycle_acc >= SPU_CYCLES_PER_SAMPLE) {
        m_cycle_acc -= SPU_CYCLES_PER_SAMPLE;
        int16_t l, r;
        MixFrame(l, r);
        m_out.push_back(l); m_out.push_back(r);
    }
}

void SpuEmulator::TakeAudio(std::vector<int16_t>& out) {
    out.clear();
    out.swap(m_out);
}

void SpuEmulator::PushCdAudio(const int16_t* stereo, size_t frames) {
    // shortcut: drops input past 1 s queued (feeder faster than 44.1 kHz); a real CD FIFO is tiny.
    if (!stereo || m_cd_fifo.size() / 2 + frames > SPU_SAMPLE_RATE) return;
    m_cd_fifo.insert(m_cd_fifo.end(), stereo, stereo + frames * 2);
}

void SpuEmulator::MixFrame(int16_t& out_l, int16_t& out_r) {
    const auto& gauss = GaussTable();
    // psx-spx SPUCNT: bit 15 enable / bit 14 unmute do not affect CD audio; bit 0 enables CD audio.
    const bool enabled = (m_spucnt & 0x8000) != 0, unmuted = (m_spucnt & 0x4000) != 0;
    const uint32_t eon = G(0x198) | ((uint32_t)(G(0x19A) & 0xFF) << 16);
    int32_t sl = 0, sr = 0, rl = 0, rr = 0;
    for (uint32_t i = 0; i < SPU_NUM_VOICES; ++i) {
        SpuVoice& v = m_voices[i];
        if (v.adsr_phase == AdsrPhase::Off) continue;
        uint32_t ph = (v.pitch_counter >> 4) & 0xFF;
        int32_t s = ((gauss[0x0FF - ph] * v.interp[0]) >> 15) + ((gauss[0x1FF - ph] * v.interp[1]) >> 15) +
                    ((gauss[0x100 + ph] * v.interp[2]) >> 15) + ((gauss[0x000 + ph] * v.interp[3]) >> 15);
        s = (Clamp16(s) * (int32_t)v.adsr_level) >> 15;
        int32_t l = (s * v.volume_left) >> 15, r = (s * v.volume_right) >> 15;
        sl += l; sr += r;
        if (eon & (1u << i)) { rl += l; rr += r; }
        StepEnvelope(v);
        v.pitch_counter += std::min<uint32_t>(v.sample_rate_pitch, 0x3FFF); // psx-spx: max pitch 3FFFh
        while (v.pitch_counter >= 0x1000) { v.pitch_counter -= 0x1000; PushSample(v); }
    }
    if (!enabled || !unmuted) sl = sr = 0;
    int32_t cl = 0, cr = 0;
    if (m_cd_fifo.size() >= 2) {
        cl = m_cd_fifo[0]; cr = m_cd_fifo[1];
        m_cd_fifo.pop_front(); m_cd_fifo.pop_front();
    }
    if (m_spucnt & 1) { // CD volume 1F801DB0h/B2h (-8000h..7FFFh); SPUCNT bit 2 feeds it to reverb
        cl = (cl * (int16_t)G(0x1B0)) >> 15; cr = (cr * (int16_t)G(0x1B2)) >> 15;
        sl += cl; sr += cr;
        if (m_spucnt & 4) { rl += cl; rr += cr; }
    }
    m_rev_phase = !m_rev_phase; // reverb runs at 22.05 kHz
    if (m_rev_phase) ReverbTick(Clamp16(rl), Clamp16(rr));
    const bool rev_on = enabled && unmuted && (m_spucnt & 0x80);
    const int32_t rev_l = rev_on ? m_rev_out_l : 0, rev_r = rev_on ? m_rev_out_r : 0;
    out_l = Clamp16(((Clamp16(sl) * m_main_l) >> 15) + rev_l);
    out_r = Clamp16(((Clamp16(sr) * m_main_r) >> 15) + rev_r);
}

} // namespace personarm

#include "core/state_io.h"

namespace personarm {
void SpuEmulator::Serialize(StateIO& io) {
    io.Tag("SPU ");
    io.Seq(m_spu_ram);
    if (io.Loading() && m_spu_ram.size() != SPU_RAM_SIZE) { io.Fail(); m_spu_ram.resize(SPU_RAM_SIZE); }
    io(m_voices, m_glob, m_main_l, m_main_r, m_endx, m_transfer_addr, m_spucnt, m_rev_cur, m_rev_phase,
       m_rev_out_l, m_rev_out_r, m_cycle_acc);
    io.Seq(m_cd_fifo);
    if (io.Loading()) m_out.clear();  // output of the session we leave
}
} // namespace personarm
