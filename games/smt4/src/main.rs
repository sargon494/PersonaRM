//! Shin Megami Tensei IV (USA) on Zakuro's desktop program with Mido's engine. The game's code is not in here: the
//! engine compiles it from the player's image, the first argument, in memory at each start (`engine/`; under a
//! second). `--recompiled <library>` still loads one that `personarm_ctr prepare` made. The rest of the command line:
//! `--mute`, `--data <dir>` (saves), `--headless <frames>` (no window, prints a report), `--help` for the others.
//! Built by the release workflow and shipped prebuilt (docs/CTR_RUNTIME.md, "Classic on Mido").
//! Adapted from smt4-recomp (MIT, see THIRD_PARTY_NOTICES.md).

fn main() {
    zakuro::run(None);
}
