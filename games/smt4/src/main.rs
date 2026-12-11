//! Shin Megami Tensei IV (USA) on Zakuro. The game's code is not in here: `personarm_ctr prepare` compiles it
//! on the player's PC into a library, and the launcher passes it with `--recompiled <library>`; the RomFS is
//! still read from the player's image, the first argument. Zakuro reads the rest of the command line:
//! `--mute`, `--data <dir>` (saves), `--headless <frames>` (no window, prints a report), `--help` for the others.
//! Built by the release workflow and shipped prebuilt (docs/CTR_RUNTIME.md, milestone 0).
//! Adapted from smt4-recomp (MIT, see THIRD_PARTY_NOTICES.md).

fn main() {
    zakuro::run(None);
}
