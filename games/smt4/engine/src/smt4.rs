//! The enhancements of Shin Megami Tensei IV (USA) on code compiled at start: widescreen, EXP / Macca / App Points
//! multipliers and easy recruit. The same enhancements as ../../overrides (C, for the library `personarm_ctr
//! prepare` makes), which explain the game's side. Adapted from smt4-recomp (MIT); how a hook enters the original
//! code follows Mido (MIT). See THIRD_PARTY_NOTICES.md.
//!
//! The launcher's cheats write a control byte each frame while they are on. A hook clears the byte it reads and
//! keeps the value for KEEP, so turning the cheat off turns the enhancement off.

use std::cell::Cell;
use std::time::{Duration, Instant};
use zakuro_aot::runtime::{mem_read32, mem_read8, mem_write32, mem_write8};
use zakuro_aot::{AotExecContext, OverrideFn};

type Cpu = recomp_abi::Context;

const TITLE: u64 = 0x0004_0000_000E_5C00;

/// The control bytes, from 0x004EFF00 (after the end of .bss: mapped, zero, never the game's).
const CONTROL: u32 = 0x004E_FF00;
const MACCA: usize = 0;
const HERO_EXP: usize = 1;
const APP_POINTS: usize = 2;
const DEMON_EXP: usize = 3;
const WIDESCREEN: usize = 4;
const RECRUIT: usize = 5;
const KEEP: Duration = Duration::from_millis(100);

/// The battle results: the hero's EXP, then each stock slot's demon's.
const RESULT_HERO_EXP: u32 = 0x35B4;
const RESULT_DEMON_EXP: u32 = 0x35B8;

const NO_CHECK: u32 = u32::MAX;

thread_local! {
    static KNOBS: Cell<[(u8, Option<Instant>); 6]> = const { Cell::new([(0, None); 6]) };
    /// The negotiation check whose debug setting is being read.
    static TALK_CHECK: Cell<u32> = const { Cell::new(NO_CHECK) };
}

/// The value the cheat of a control byte asks for, 0 when it is off.
unsafe fn knob(cpu: &mut Cpu, which: usize) -> u8 {
    let address = CONTROL + which as u32;
    let mut knobs = KNOBS.get();
    let value = mem_read8(cpu, address);
    if value != 0 {
        mem_write8(cpu, address, 0);
        knobs[which] = (value, Some(Instant::now()));
        KNOBS.set(knobs);
        return value;
    }
    match knobs[which] {
        (kept, Some(at)) if at.elapsed() < KEEP => kept,
        _ => 0,
    }
}

/// A positive gain times a multiplier, no more than an i32 holds. Spending and losses stay as they are.
fn times(gain: u32, multiplier: u8) -> u32 {
    if gain as i32 <= 0 || multiplier <= 1 {
        return gain;
    }
    (gain as u64 * multiplier as u64).min(i32::MAX as u64) as u32
}

unsafe fn boost(cpu: &mut Cpu, which: usize, gain: u32) -> u32 {
    let multiplier = knob(cpu, which);
    times(gain, multiplier)
}

/// The console's aspect made wider, any other left alone (the bottom screen's).
fn widen(bits: u32, shape: u8) -> u32 {
    let wide = match shape {
        1 => 16.0f32 / 9.0,
        2 => 21.0 / 9.0,
        _ => return bits,
    };
    if (f32::from_bits(bits) - 400.0 / 240.0).abs() > 0.001 { bits } else { wide.to_bits() }
}

/// What a negotiation check's debug setting reads as with easy recruit on, see ../../overrides/recruit.c.
fn easy_talk(check: u32, value: u32) -> u32 {
    match check {
        12 | 20 | 22 | 24 => 1, // the answer works; refusing, lacking what it asks and a robbery go well
        15 | 16 => 2,           // it does not run off with a gift nor cut the talk short
        7 | 21 | 23 => 0,       // not angry from the start, giving works, it does not run away
        _ => value,
    }
}

/// Runs the game's own function behind a hook; false when it stopped before returning.
unsafe fn original(ec: *mut AotExecContext, body: *const u8) -> bool {
    let enter: OverrideFn = std::mem::transmute((*ec).aot_enter_ptr);
    (*ec).ctx.depth += 1;
    enter(ec, body);
    (*ec).ctx.depth -= 1;
    (*ec).ctx.exit == recomp_abi::EXIT_NONE
}

/// The callers a hook acts for: the address it returns to.
const AFTER_HERO_EXP: u32 = 0x0018_CF98;
const BEFORE_DEMON_EXP: u32 = 0x0018_D170;
const TALK_CHECK_INDEX: u32 = 0x002F_1290;
const TALK_CHECK_RESULT: u32 = 0x002F_12A0;

unsafe fn hook<const PC: u32>(ec: *mut AotExecContext, body: *const u8) {
    let cpu = &mut (*ec).ctx;
    cpu.r[15] = PC;
    cpu.thumb = 0;
    if cpu.depth >= 2048 {
        cpu.exit = recomp_abi::EXIT_UNWIND;
        return;
    }
    let from = cpu.r[14];
    match PC {
        // addMacca(delta), addAppPoints(delta)
        0x0029_5EAC => cpu.r[0] = boost(cpu, MACCA, cpu.r[0]),
        0x0026_E8A0 => cpu.r[0] = boost(cpu, APP_POINTS, cpu.r[0]),
        // the hero's new level from (level, &exp), called right after exp += gain: add the rest of the gain,
        // also to the sum the caller keeps in r7
        0x003C_2010 if from == AFTER_HERO_EXP => {
            let gain = mem_read32(cpu, cpu.r[4].wrapping_add(RESULT_HERO_EXP));
            let more = boost(cpu, HERO_EXP, gain).wrapping_sub(gain);
            let exp = mem_read32(cpu, cpu.r[1]).wrapping_add(more);
            mem_write32(cpu, cpu.r[1], exp);
            cpu.r[7] = cpu.r[7].wrapping_add(more);
        }
        // the demon of a slot, called right before its gain is read from the results, which is where it is boosted:
        // the game reads it again to undo the add in some cases
        0x002A_89E4 if from == BEFORE_DEMON_EXP => {
            let slot = mem_read8(cpu, cpu.r[9].wrapping_add(0xF0)) as i8 as i32 as u32;
            let at = cpu.r[4].wrapping_add(RESULT_DEMON_EXP).wrapping_add(slot.wrapping_mul(4));
            let gain = mem_read32(cpu, at);
            let boosted = boost(cpu, DEMON_EXP, gain);
            if boosted != gain {
                mem_write32(cpu, at, boosted);
            }
        }
        // the script's argument: which check; then the setting on its way back to the script
        0x0029_6F60 if from == TALK_CHECK_INDEX => {
            TALK_CHECK.set(NO_CHECK);
            if original(ec, body) {
                TALK_CHECK.set((*ec).ctx.r[0]);
            }
            return;
        }
        0x0028_DF54 if from == TALK_CHECK_RESULT => {
            if knob(cpu, RECRUIT) != 0 {
                cpu.r[0] = easy_talk(TALK_CHECK.get(), cpu.r[0]);
            }
        }
        // the projection's aspect in s1, the camera's in s3
        0x002B_761C | 0x002C_1FFC => {
            let register = cpu.vfp.add(if PC == 0x002B_761C { 1 } else { 3 });
            let shape = knob(cpu, WIDESCREEN);
            *register = widen(*register, shape);
        }
        _ => {}
    }
    original(ec, body);
}

#[cfg(target_arch = "x86_64")]
unsafe extern "sysv64" fn enter<const PC: u32>(ec: *mut AotExecContext, body: *const u8) {
    hook::<PC>(ec, body)
}
#[cfg(not(target_arch = "x86_64"))]
unsafe extern "C" fn enter<const PC: u32>(ec: *mut AotExecContext, body: *const u8) {
    hook::<PC>(ec, body)
}

/// Each hook with the words of the code it relies on.
type Hook = (u32, OverrideFn, &'static [(u32, u32)]);
const HOOKS: &[Hook] = &[
    (0x0029_5EAC, enter::<0x0029_5EAC>, &[(0x0029_5EAC, 0xE92D_4070)]),
    (0x0026_E8A0, enter::<0x0026_E8A0>, &[(0x0026_E8A0, 0xE59F_1050)]),
    (0x003C_2010, enter::<0x003C_2010>, &[(0x0018_CF84, 0xE081_7000), (0x003C_2010, 0xE92D_41F0)]),
    (0x002A_89E4, enter::<0x002A_89E4>, &[(0x0018_D190, 0xE590_0000), (0x002A_89E4, 0xE59F_2018)]),
    (0x0029_6F60, enter::<0x0029_6F60>, &[(0x002F_1298, 0xE590_02A8), (0x0029_6F60, 0xE59F_1090)]),
    (0x0028_DF54, enter::<0x0028_DF54>, &[(0x002F_1298, 0xE590_02A8), (0x0028_DF54, 0xE59F_1010)]),
    (0x002B_761C, enter::<0x002B_761C>, &[(0x002B_761C, 0xE92D_4010)]),
    (0x002C_1FFC, enter::<0x002C_1FFC>, &[(0x002C_1FFC, 0xE92D_4070)]),
];

/// The hooks for a title's code: none for another title, and none where a mod changed what one relies on.
pub fn hooks(program_id: u64, code: &[u8], base: u32) -> Vec<(u32, OverrideFn)> {
    if program_id != TITLE {
        return Vec::new();
    }
    let word = |at: u32| code.get((at - base) as usize..)?.first_chunk::<4>().map(|b| u32::from_le_bytes(*b));
    let (on, off): (Vec<&Hook>, Vec<&Hook>) = HOOKS.iter().partition(|h| h.2.iter().all(|&(at, w)| word(at) == Some(w)));
    for h in off {
        log::warn!("the code around {:#010X} is not the game's own, its enhancement is off", h.0);
    }
    on.iter().map(|h| (h.0, h.1)).collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn gains_grow_and_losses_do_not() {
        assert_eq!(times(100, 3), 300);
        assert_eq!(times(100, 0), 100);
        assert_eq!(times(-5i32 as u32, 3), -5i32 as u32);
        assert_eq!(times(0x7000_0000, 5), i32::MAX as u32);
    }

    #[test]
    fn only_the_top_screens_aspect_widens() {
        assert_eq!(widen((400.0f32 / 240.0).to_bits(), 1), (16.0f32 / 9.0).to_bits());
        assert_eq!(widen((400.0f32 / 240.0).to_bits(), 0), (400.0f32 / 240.0).to_bits());
        assert_eq!(widen((320.0f32 / 240.0).to_bits(), 2), (320.0f32 / 240.0).to_bits());
    }

    #[test]
    fn hooks_need_the_games_own_code() {
        assert!(hooks(TITLE, &[], 0x0010_0000).is_empty());
        assert!(hooks(TITLE + 1, &[0; 16], 0x0010_0000).is_empty());
    }
}
