//! Shin Megami Tensei IV (USA): the game's code, recompiled ahead of time by 3dsrecomp, run by Zakuro.
//! Everything but the code (the RomFS) is still read from the player's image, so the image is the
//! first argument. Zakuro reads the rest of the command line: `--mute`, `--data <dir>` (saves),
//! `--headless <frames>` (no window, prints a report), `--help` for the others.
//! Adapted from smt4-recomp (MIT, see THIRD_PARTY_NOTICES.md).

use std::ffi::c_void;
use std::ptr::addr_of;

const TITLE_ID: u64 = 0x0004_0000_000E_5C00;

extern "C" {
    static recomp_abi: u32;
    static recomp_entry_count: u32;
    static recomp_entries: u8;
    static recomp_module_count: u32;
    static recomp_modules: u8;
}

fn main() {
    // SAFETY: the tables 3dsrecomp wrote beside the code that build.rs links in
    let code = unsafe {
        zakuro::Linked::new(
            TITLE_ID,
            recomp_abi,
            addr_of!(recomp_entries) as *const c_void,
            recomp_entry_count,
            addr_of!(recomp_modules) as *const c_void,
            recomp_module_count,
        )
    };
    zakuro::run(Some(code));
}
