#include "cpu_context.h"
#include "core/logger.h"
#include "recomp/mips_decode.h"

#include <cstdio>

static std::string PcHex(uint32_t pc) { char b[12]; std::snprintf(b, sizeof b, "0x%08X", pc); return b; }

namespace personarm {

CpuContext::CpuContext() {
    Reset();
}

void CpuContext::Reset() {
    m_regs.gpr.fill(0);
    m_regs.pc = 0x80010000; // Standard PS-X EXE entry point
    m_regs.hi = 0;
    m_regs.lo = 0;
    m_regs.cp0_status = 0;
    m_regs.cp0_cause = 0;
    m_regs.cp0_epc = 0;
    m_cycles = 0;

    m_next_pc = m_regs.pc + 4;
    m_load_delay_reg = 0;
    m_load_delay_val = 0;
    m_prev_was_branch = false;
    m_cp0_badvaddr = 0;
    m_gte.Reset();
}

uint32_t CpuContext::GetGPR(uint32_t index) const {
    if (index >= 32) return 0;
    return m_regs.gpr[index];
}

void CpuContext::SetGPR(uint32_t index, uint32_t value) {
    if (index == 0 || index >= 32) return; // r0 is hardwired to 0
    m_regs.gpr[index] = value;
}

void CpuContext::SetMemoryHooks(ReadMemoryFunc read_fn, WriteMemoryFunc write_fn) {
    m_read_memory = std::move(read_fn);
    m_write_memory = std::move(write_fn);
}

void CpuContext::ScheduleBranch(uint32_t target_address) {
    m_next_pc = target_address;
}

void CpuContext::RaiseException(uint32_t exc_code) {
    // psx-spx "COP0 - Exception Handling": EPC/BD, ExcCode, push the KU/IE stack, jump to vector.
    m_regs.cp0_epc = m_in_delay_slot ? m_current_pc - 4 : m_current_pc;
    m_regs.cp0_cause = (m_regs.cp0_cause & ~0x8000007Cu) | (exc_code << 2) | (m_in_delay_slot ? 0x80000000u : 0);
    m_regs.cp0_status = (m_regs.cp0_status & ~0x3Fu) | ((m_regs.cp0_status << 2) & 0x3Fu);
    m_regs.pc = (m_regs.cp0_status & 0x00400000u) ? 0xBFC00180u : 0x80000080u; // BEV
    m_next_pc = m_regs.pc + 4;
}

void CpuContext::SetIrqLine(bool asserted) {
    // psx-spx "Interrupt Control": CAUSE bit 10 mirrors (I_STAT AND I_MASK) != 0; it is not a latch.
    m_regs.cp0_cause = asserted ? (m_regs.cp0_cause | 0x400u) : (m_regs.cp0_cause & ~0x400u);
}

void CpuContext::Step() {
    if (!m_read_memory) {
        m_regs.pc += 4;
        m_cycles++;
        return;
    }

    // psx-spx "COP0 - Exception Handling": Int (ExcCode 00h) is taken at an instruction boundary
    // when SR.IEc is set and a CAUSE.IP bit (8-15) is enabled by SR.IM. EPC = the opcode not yet
    // executed, or its branch (BD) when it sits in a delay slot.
    // shortcut: the GTE-command quirk (an interrupted COP2 command still executes) is not
    // modelled; harmless while the HLE returns to EPC, matters once a real kernel handler runs.
    if ((m_regs.cp0_status & 1u) && (m_regs.cp0_status & m_regs.cp0_cause & 0xFF00u)) {
        if (m_load_delay_reg != 0) { // the in-flight load still completes
            SetGPR(m_load_delay_reg, m_load_delay_val);
            m_load_delay_reg = 0;
        }
        m_current_pc = m_regs.pc;
        m_in_delay_slot = m_prev_was_branch;
        m_prev_was_branch = false;
        RaiseException(0x00);
        return;
    }

    // Load delay: the instruction right after a load still sees the OLD register value,
    // so the previous load is only written back after this instruction has executed.
    m_prev_load_reg = m_load_delay_reg;
    m_prev_load_val = m_load_delay_val;
    m_load_delay_reg = 0;

    uint32_t current_pc = m_regs.pc;
    uint32_t opcode = m_read_memory(current_pc, 4);
    m_current_pc = current_pc;
    m_in_delay_slot = m_prev_was_branch;
    m_prev_was_branch = recomp::OwnsDelaySlot(opcode);

    // Two-stage PC pipeline: a taken branch rewrites m_next_pc, so the delay slot
    // (already in m_regs.pc) runs once and the target follows it.
    m_regs.pc = m_next_pc;
    m_next_pc += 4;

    ExecuteInstruction(opcode);
    // A newer load to the same register supersedes the old one.
    if (m_prev_load_reg != 0 && m_load_delay_reg != m_prev_load_reg) {
        SetGPR(m_prev_load_reg, m_prev_load_val);
    }
    m_cycles++;
}

void CpuContext::ExecuteInstruction(uint32_t opcode) {
    using namespace recomp;  // shared field accessors (src/recomp/mips_decode.h)
    uint32_t op     = OpOf(opcode);
    uint32_t rs     = RsOf(opcode);
    uint32_t rt     = RtOf(opcode);
    uint32_t rd     = RdOf(opcode);
    uint32_t shamt  = ShamtOf(opcode);
    uint32_t funct  = FunctOf(opcode);
    uint16_t imm    = static_cast<uint16_t>(ImmOf(opcode));
    int32_t  simm   = SImmOf(opcode);
    uint32_t target = TargetOf(opcode);

    uint32_t rs_val = GetGPR(rs);
    uint32_t rt_val = GetGPR(rt);

    switch (op) {
        case 0x00: // SPECIAL (R-type instructions)
            switch (funct) {
                case 0x00: // SLL
                    SetGPR(rd, rt_val << shamt);
                    break;
                case 0x02: // SRL
                    SetGPR(rd, rt_val >> shamt);
                    break;
                case 0x03: // SRA
                    SetGPR(rd, static_cast<uint32_t>(static_cast<int32_t>(rt_val) >> shamt));
                    break;
                case 0x04: // SLLV
                    SetGPR(rd, rt_val << (rs_val & 0x1F));
                    break;
                case 0x06: // SRLV
                    SetGPR(rd, rt_val >> (rs_val & 0x1F));
                    break;
                case 0x07: // SRAV
                    SetGPR(rd, static_cast<uint32_t>(static_cast<int32_t>(rt_val) >> (rs_val & 0x1F)));
                    break;
                case 0x08: // JR (Jump Register)
                    ScheduleBranch(rs_val);
                    break;
                case 0x09: // JALR (Jump and Link Register)
                    SetGPR(rd != 0 ? rd : 31, m_regs.pc + 4);
                    ScheduleBranch(rs_val);
                    break;
                case 0x0C: // SYSCALL
                    RaiseException(0x08);
                    break;
                case 0x0D: // BREAK
                    RaiseException(0x09);
                    break;
                case 0x10: // MFHI
                    SetGPR(rd, m_regs.hi);
                    break;
                case 0x11: // MTHI
                    m_regs.hi = rs_val;
                    break;
                case 0x12: // MFLO
                    SetGPR(rd, m_regs.lo);
                    break;
                case 0x13: // MTLO
                    m_regs.lo = rs_val;
                    break;
                case 0x18: { // MULT (signed)
                    int64_t res = static_cast<int64_t>(static_cast<int32_t>(rs_val)) *
                                  static_cast<int64_t>(static_cast<int32_t>(rt_val));
                    m_regs.lo = static_cast<uint32_t>(res & 0xFFFFFFFF);
                    m_regs.hi = static_cast<uint32_t>((res >> 32) & 0xFFFFFFFF);
                    break;
                }
                case 0x19: { // MULTU (unsigned)
                    uint64_t res = static_cast<uint64_t>(rs_val) * static_cast<uint64_t>(rt_val);
                    m_regs.lo = static_cast<uint32_t>(res & 0xFFFFFFFF);
                    m_regs.hi = static_cast<uint32_t>((res >> 32) & 0xFFFFFFFF);
                    break;
                }
                case 0x1A: // DIV (signed)
                    // R3000A never traps on divide; results for the edge cases per psx-spx.
                    if (rt_val == 0) {
                        m_regs.lo = (static_cast<int32_t>(rs_val) < 0) ? 1u : 0xFFFFFFFFu;
                        m_regs.hi = rs_val;
                    } else if (rs_val == 0x80000000u && rt_val == 0xFFFFFFFFu) {
                        m_regs.lo = 0x80000000u; // INT_MIN / -1 (UB in C++)
                        m_regs.hi = 0;
                    } else {
                        m_regs.lo = static_cast<uint32_t>(static_cast<int32_t>(rs_val) / static_cast<int32_t>(rt_val));
                        m_regs.hi = static_cast<uint32_t>(static_cast<int32_t>(rs_val) % static_cast<int32_t>(rt_val));
                    }
                    break;
                case 0x1B: // DIVU (unsigned)
                    if (rt_val == 0) {
                        m_regs.lo = 0xFFFFFFFFu;
                        m_regs.hi = rs_val;
                    } else {
                        m_regs.lo = rs_val / rt_val;
                        m_regs.hi = rs_val % rt_val;
                    }
                    break;
                case 0x20: { // ADD (traps on signed overflow, rd untouched)
                    uint32_t res = rs_val + rt_val;
                    if (~(rs_val ^ rt_val) & (rs_val ^ res) & 0x80000000u) RaiseException(0x0C);
                    else SetGPR(rd, res);
                    break;
                }
                case 0x21: // ADDU
                    SetGPR(rd, rs_val + rt_val);
                    break;
                case 0x22: { // SUB (traps on signed overflow, rd untouched)
                    uint32_t res = rs_val - rt_val;
                    if ((rs_val ^ rt_val) & (rs_val ^ res) & 0x80000000u) RaiseException(0x0C);
                    else SetGPR(rd, res);
                    break;
                }
                case 0x23: // SUBU
                    SetGPR(rd, rs_val - rt_val);
                    break;
                case 0x24: // AND
                    SetGPR(rd, rs_val & rt_val);
                    break;
                case 0x25: // OR
                    SetGPR(rd, rs_val | rt_val);
                    break;
                case 0x26: // XOR
                    SetGPR(rd, rs_val ^ rt_val);
                    break;
                case 0x27: // NOR
                    SetGPR(rd, ~(rs_val | rt_val));
                    break;
                case 0x2A: // SLT (Set on Less Than, signed)
                    SetGPR(rd, (static_cast<int32_t>(rs_val) < static_cast<int32_t>(rt_val)) ? 1 : 0);
                    break;
                case 0x2B: // SLTU (Set on Less Than, unsigned)
                    SetGPR(rd, (rs_val < rt_val) ? 1 : 0);
                    break;
                default:
                    PRM_LOG_WARN("CPU", "Unknown SPECIAL funct: " + std::to_string(funct) + " at pc " + PcHex(m_current_pc));
                    break;
            }
            break;

        case 0x01: { // REGIMM (Branch condition sub-opcodes)
            bool condition = false;
            int32_t sval = static_cast<int32_t>(rs_val);
            if (rt == 0x00) condition = (sval < 0);            // BLTZ
            else if (rt == 0x01) condition = (sval >= 0);     // BGEZ
            else if (rt == 0x10) {                            // BLTZAL
                SetGPR(31, m_regs.pc + 4);
                condition = (sval < 0);
            }
            else if (rt == 0x11) {                            // BGEZAL
                SetGPR(31, m_regs.pc + 4);
                condition = (sval >= 0);
            }

            if (condition) {
                ScheduleBranch(m_regs.pc + (static_cast<uint32_t>(simm) << 2));
            }
            break;
        }

        case 0x02: // J (Jump)
            ScheduleBranch((m_regs.pc & 0xF0000000) | (target << 2));
            break;

        case 0x03: // JAL (Jump and Link)
            SetGPR(31, m_regs.pc + 4);
            ScheduleBranch((m_regs.pc & 0xF0000000) | (target << 2));
            break;

        case 0x04: // BEQ (Branch on Equal)
            if (rs_val == rt_val) {
                ScheduleBranch(m_regs.pc + (static_cast<uint32_t>(simm) << 2));
            }
            break;

        case 0x05: // BNE (Branch on Not Equal)
            if (rs_val != rt_val) {
                ScheduleBranch(m_regs.pc + (static_cast<uint32_t>(simm) << 2));
            }
            break;

        case 0x06: // BLEZ (Branch on Less Than or Equal to Zero)
            if (static_cast<int32_t>(rs_val) <= 0) {
                ScheduleBranch(m_regs.pc + (static_cast<uint32_t>(simm) << 2));
            }
            break;

        case 0x07: // BGTZ (Branch on Greater Than Zero)
            if (static_cast<int32_t>(rs_val) > 0) {
                ScheduleBranch(m_regs.pc + (static_cast<uint32_t>(simm) << 2));
            }
            break;

        case 0x08: { // ADDI (traps on signed overflow, rt untouched)
            uint32_t uimm = static_cast<uint32_t>(simm);
            uint32_t res = rs_val + uimm;
            if (~(rs_val ^ uimm) & (rs_val ^ res) & 0x80000000u) RaiseException(0x0C);
            else SetGPR(rt, res);
            break;
        }
        case 0x09: // ADDIU
            SetGPR(rt, rs_val + simm);
            break;

        case 0x0A: // SLTI (signed)
            SetGPR(rt, (static_cast<int32_t>(rs_val) < simm) ? 1 : 0);
            break;

        case 0x0B: // SLTIU (unsigned)
            SetGPR(rt, (rs_val < static_cast<uint32_t>(simm)) ? 1 : 0);
            break;

        case 0x0C: // ANDI
            SetGPR(rt, rs_val & imm);
            break;

        case 0x0D: // ORI
            SetGPR(rt, rs_val | imm);
            break;

        case 0x0E: // XORI
            SetGPR(rt, rs_val ^ imm);
            break;

        case 0x0F: // LUI
            SetGPR(rt, static_cast<uint32_t>(imm) << 16);
            break;

        case 0x10: // COP0 (Coprocessor 0 - System Control)
            if (rs == 0x00) { // MFC0 rt, rd (load delay, like memory loads)
                uint32_t val = rt_val; // unmodelled registers keep the old value (GAP-CPU-07)
                if (rd == 8) val = m_cp0_badvaddr;
                else if (rd == 12) val = m_regs.cp0_status;
                else if (rd == 13) val = m_regs.cp0_cause;
                else if (rd == 14) val = m_regs.cp0_epc;
                m_load_delay_reg = rt;
                m_load_delay_val = val;
            } else if (rs == 0x04) { // MTC0 rt, rd
                if (rd == 12) m_regs.cp0_status = rt_val;
                else if (rd == 13) m_regs.cp0_cause = (m_regs.cp0_cause & ~0x300u) | (rt_val & 0x300u); // only IP0-1 are R/W
                else if (rd == 14) m_regs.cp0_epc = rt_val;
            } else if (funct == 0x10 && (opcode & 0x02000000) != 0) { // RFE (Restore From Exception)
                m_regs.cp0_status = (m_regs.cp0_status & ~0x0F) | ((m_regs.cp0_status >> 2) & 0x0F);
            }
            break;

        case 0x12: // COP2 (Coprocessor 2 - GTE)
            if ((opcode & 0x02000000) != 0) {
                // GTE Command execution (bit 25 is set)
                m_gte.ExecuteCommand(opcode);
            } else {
                switch (rs) {
                    case 0x00: // MFC2 rt, rd (load delay)
                        m_load_delay_reg = rt;
                        m_load_delay_val = m_gte.ReadDataRegister(rd);
                        break;
                    case 0x02: // CFC2 rt, rd (load delay)
                        m_load_delay_reg = rt;
                        m_load_delay_val = m_gte.ReadControlRegister(rd);
                        break;
                    case 0x04: // MTC2 rt, rd
                        m_gte.WriteDataRegister(rd, rt_val);
                        break;
                    case 0x06: // CTC2 rt, rd
                        m_gte.WriteControlRegister(rd, rt_val);
                        break;
                    default:
                        break;
                }
            }
            break;

        // Memory Loads (with Load Delay Slot simulation)
        case 0x20: { // LB (Load Byte signed)
            if (m_read_memory) {
                uint32_t addr = rs_val + simm;
                int8_t val = static_cast<int8_t>(m_read_memory(addr, 1));
                m_load_delay_reg = rt;
                m_load_delay_val = static_cast<int32_t>(val);
            }
            break;
        }
        case 0x21: { // LH (Load Halfword signed)
            if (m_read_memory) {
                uint32_t addr = rs_val + simm;
                if (addr & 1) { m_cp0_badvaddr = addr; RaiseException(0x04); break; } // AdEL
                int16_t val = static_cast<int16_t>(m_read_memory(addr, 2));
                m_load_delay_reg = rt;
                m_load_delay_val = static_cast<int32_t>(val);
            }
            break;
        }
        case 0x22: { // LWL (Load Word Left - Little Endian)
            if (m_read_memory) {
                uint32_t addr = rs_val + simm;
                uint32_t aligned_addr = addr & ~3;
                uint32_t shift = (addr & 3) * 8;
                uint32_t aligned_val = m_read_memory(aligned_addr, 4);

                uint32_t cur_val = (m_prev_load_reg == rt) ? m_prev_load_val : rt_val;
                uint32_t mask = 0x00FFFFFF >> shift;
                uint32_t result = (cur_val & mask) | (aligned_val << (24 - shift));

                m_load_delay_reg = rt;
                m_load_delay_val = result;
            }
            break;
        }
        case 0x23: { // LW (Load Word)
            if (m_read_memory) {
                uint32_t addr = rs_val + simm;
                if (addr & 3) { m_cp0_badvaddr = addr; RaiseException(0x04); break; } // AdEL
                uint32_t val = m_read_memory(addr, 4);
                m_load_delay_reg = rt;
                m_load_delay_val = val;
            }
            break;
        }
        case 0x24: { // LBU (Load Byte unsigned)
            if (m_read_memory) {
                uint32_t addr = rs_val + simm;
                uint8_t val = static_cast<uint8_t>(m_read_memory(addr, 1));
                m_load_delay_reg = rt;
                m_load_delay_val = val;
            }
            break;
        }
        case 0x25: { // LHU (Load Halfword unsigned)
            if (m_read_memory) {
                uint32_t addr = rs_val + simm;
                if (addr & 1) { m_cp0_badvaddr = addr; RaiseException(0x04); break; } // AdEL
                uint16_t val = static_cast<uint16_t>(m_read_memory(addr, 2));
                m_load_delay_reg = rt;
                m_load_delay_val = val;
            }
            break;
        }
        case 0x26: { // LWR (Load Word Right - Little Endian)
            if (m_read_memory) {
                uint32_t addr = rs_val + simm;
                uint32_t aligned_addr = addr & ~3;
                uint32_t shift = (addr & 3) * 8;
                uint32_t aligned_val = m_read_memory(aligned_addr, 4);

                uint32_t cur_val = (m_prev_load_reg == rt) ? m_prev_load_val : rt_val;
                uint32_t mask = (shift == 0) ? 0x00000000 : (0xFFFFFF00 << (24 - shift));
                uint32_t result = (cur_val & mask) | (aligned_val >> shift);

                m_load_delay_reg = rt;
                m_load_delay_val = result;
            }
            break;
        }

        // Memory Stores
        case 0x28: // SB (Store Byte)
            if (m_write_memory) {
                m_write_memory(rs_val + simm, rt_val & 0xFF, 1);
            }
            break;

        case 0x29: { // SH (Store Halfword)
            uint32_t addr = rs_val + simm;
            if (addr & 1) { m_cp0_badvaddr = addr; RaiseException(0x05); break; } // AdES
            if (m_write_memory) {
                m_write_memory(addr, rt_val & 0xFFFF, 2);
            }
            break;
        }

        case 0x2A: { // SWL (Store Word Left - Little Endian)
            if (m_read_memory && m_write_memory) {
                uint32_t addr = rs_val + simm;
                uint32_t aligned_addr = addr & ~3;
                uint32_t shift = (addr & 3) * 8;
                uint32_t cur_mem = m_read_memory(aligned_addr, 4);

                uint32_t mask = 0xFFFFFF00 << shift;
                uint32_t result = (cur_mem & mask) | (rt_val >> (24 - shift));
                m_write_memory(aligned_addr, result, 4);
            }
            break;
        }

        case 0x2B: { // SW (Store Word)
            uint32_t addr = rs_val + simm;
            if (addr & 3) { m_cp0_badvaddr = addr; RaiseException(0x05); break; } // AdES
            if (m_write_memory) {
                m_write_memory(addr, rt_val, 4);
            }
            break;
        }

        case 0x2E: { // SWR (Store Word Right - Little Endian)
            if (m_read_memory && m_write_memory) {
                uint32_t addr = rs_val + simm;
                uint32_t aligned_addr = addr & ~3;
                uint32_t shift = (addr & 3) * 8;
                uint32_t cur_mem = m_read_memory(aligned_addr, 4);

                uint32_t mask = (shift == 0) ? 0x00000000 : (0x00FFFFFF >> (24 - shift));
                uint32_t result = (cur_mem & mask) | (rt_val << shift);
                m_write_memory(aligned_addr, result, 4);
            }
            break;
        }

        case 0x32: { // LWC2 (Load Word to Coprocessor 2 Data Register)
            if (m_read_memory) {
                uint32_t addr = rs_val + simm;
                uint32_t val = m_read_memory(addr, 4);
                m_gte.WriteDataRegister(rt, val);
            }
            break;
        }

        case 0x3A: { // SWC2 (Store Word from Coprocessor 2 Data Register)
            if (m_write_memory) {
                uint32_t addr = rs_val + simm;
                m_write_memory(addr, m_gte.ReadDataRegister(rt), 4);
            }
            break;
        }

        default:
            PRM_LOG_WARN("CPU", "Unimplemented opcode: " + std::to_string(op) + " at pc " + PcHex(m_current_pc));
            break;
    }
}

} // namespace personarm

#include "core/state_io.h"

#include <cstring>

namespace personarm {
void CpuContext::Serialize(StateIO& io) {
    io.Tag("CPU ");
    io(m_regs, m_cycles, m_next_pc, m_current_pc, m_prev_was_branch, m_in_delay_slot, m_cp0_badvaddr,
       m_load_delay_reg, m_load_delay_val, m_prev_load_reg, m_prev_load_val);
    io.Tag("GTE ");
    // The Gte is trivially copyable but also holds session settings (widescreen factor, a tracker pointer):
    // states store them neutral and a load keeps this session's, never another process's pointer.
    // Copies go through memcpy: the state stores the object's bytes, padding included, and an assignment
    // leaves padding unspecified (re-saving a loaded state then differed on Linux).
    Gte g;
    std::memcpy(static_cast<void*>(&g), &m_gte, sizeof g);
    g.KeepSessionConfig(Gte{});
    io(g);
    g.KeepSessionConfig(m_gte);
    std::memcpy(static_cast<void*>(&m_gte), &g, sizeof g);
}
} // namespace personarm
