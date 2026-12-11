# 3DS runtime roadmap (CTR)

PersonaRM plays Persona 2 by recompiling the player's own PS1 disc to native code on their PC
(docs/NATIVE_CODE.md). The same idea, applied to the Nintendo 3DS, is the plan for Shin Megami Tensei IV.
CTR is the 3DS's internal code name; the code lives in `src/ctr/` and `tools/personarm_ctr/`.

## Why

- **The same model as Persona 2.** The player brings their own decrypted cartridge image; nothing derived
  from the game is shipped or downloaded. The game's ARM11 code is recompiled on the player's PC.
- **Control.** The pieces are pinned at known commits and wrapped by our own launcher, settings, saves and
  reports, so behaviour does not change under us.
- **Licences.** PersonaRM is GPL-3.0-or-later. Everything it builds on must be compatible and credited in
  `THIRD_PARTY_NOTICES.md`.
- **Reuse.** One pipeline for SMT IV, then SMT IV: Apocalypse and the Japanese release, and later other 3DS
  games.

## Target

Shin Megami Tensei IV, USA (title `00040000000E5C00`, product `CTR-P-AMXE`) first. Then Japan
(`0004000000088A00`) and SMT IV: Apocalypse (USA `000400000019A200`, Europe `00040000001A6B00`).

## Architecture

Decided by the owner: the runtime builds on two projects by fearkov, fetched at pinned commits at build
time on the player's PC, never vendored, with their MIT notices in `THIRD_PARTY_NOTICES.md`:

| Piece | Role | Licence |
|---|---|---|
| 3dsrecomp | static recompiler: the game's ARM11/Thumb code to native code | MIT declared in Cargo.toml, no LICENSE file; we asked the author to add one (github.com/fearkov/3dsrecomp/issues/9); we go by the declared MIT, with its notice in THIRD_PARTY_NOTICES.md |
| Zakuro | runtime: high-level emulation of the 3DS kernel and services, GPU, audio | MIT |
| `src/ctr` (ours) | cartridge reader: identifies and checks the player's image, gives the recompiler `.code`, the exheader and the RomFS | GPL-3.0-or-later |
| launcher (ours) | lists the game, runs the first-run preparation, settings, saves, reports | GPL-3.0-or-later |

By analogy with the Persona 2 side: `src/ctr` is what `src/loader/disc_reader` is for the PS1 disc;
3dsrecomp is what `tools/personarm_native` is for MIPS; Zakuro takes the place of our PS1 hardware runtime
(`src/hw`, `src/rendering`, `src/audio`), but at the level of the 3DS operating system's services (the
game asks `gsp::Gpu` for a frame, `fs:USER` for a file) rather than of the bare hardware. Generated code
and extracted game data stay on the player's PC, as with Persona 2.

How they are driven (step 1): `3dsrecomp port <image> <dir>` reads the image itself, writes the game's code as C
(about 194 MiB for SMT IV) and compiles it with gcc into `librecomp.a`; a small Rust crate (`games/smt4`) links
that archive with Zakuro and is the game program. Zakuro reads the RomFS from the image at run time, so the image
stays the program's first argument.

## What the game asks for (measured with step 0)

From `personarm_ctr info` on the owner's decrypted images. SMT IV USA:

| | |
|---|---|
| process name | `sdds4` |
| text | `0x00100000`, 767 pages, `0x2FE624` bytes |
| rodata | `0x003FF000`, 44 pages, `0x2BB78` bytes |
| data | `0x0042B000`, 76 pages, `0x4B644` bytes; BSS `0x797F0`; stack `0x4000` |
| ExeFS `.code` | 2,141,328 bytes compressed, 3,633,152 decompressed (all 887 pages); SHA-256 ok |
| kernel | version 2.32, 512 handles, 51 system calls, maps `0x1FF50000-0x1FF58000`, `0x1FF70000-0x1FF78000`, read-only `0x1F000000-0x1F600000` |
| dependencies | 30 system modules |
| RomFS | 20,126 files, 1,857,263,434 bytes |

Services the exheader allows (30): `APT:U $hioFIO $hostio0 $hostio1 ac:u boss:U cam:u cecd:u cfg:u
dlp:FKCL dlp:SRVR dsp::DSP frd:u fs:USER gsp::Gpu hid:USER http:C mic:u ndm:u news:u nwm::UDS ptm:u
pxi:dev soc:U ssl:C y2r:u ldr:ro ir:USER nim:aoc am:app`. The list says what the game *may* open, not what
it uses; `$hioFIO`/`$hostio*` are development host-IO ports and are probably never opened in the retail game
(guess).

The other images: Japan has the same layout (text 768 pages, `.code` 3,637,248 bytes, same 30 services,
20,123 RomFS files). Apocalypse USA and Europe: text 1062/1061 pages, `.code` 5,001,216 bytes, kernel 2.50,
33 services (adds `APT:A act:u nfc:u qtm:u`, drops `APT:U`), 22,043 RomFS files. All four images are
NoCrypto, and every ExeFS and exheader hash checks.

## Steps

Each step ends when its "done when" is true on the owner's images.

### Step 0: cartridge reader (done)

`src/ctr/cartridge.*` and `personarm_ctr` read a decrypted .3ds/.cci: NCSD partition table, NCCH of the
game, exheader (code set, stack, BSS, dependencies, services, kernel capabilities), ExeFS with SHA-256
checks, `.code` decompression (checked against the code set), RomFS tree. Encrypted images are refused with
"this image is encrypted; decrypt it with your own console first"; no console key is in the code. Images
are read on demand (2 GiB files). The launcher will use it to identify and check the player's image.

Done when: `info` works on the four images with every hash ok, `extract --code` gives a `.code` that matches
the code set, unit tests cover every parser path with synthetic images. **Done.**

### Step 1: build pipeline (done)

One command turns the player's image into the game program:

    personarm_ctr prepare <image> --out <dir> [--low-priority]

Where things are:

- `games/smt4/`: the game crate (adapted from smt4-recomp, MIT): `src/main.rs` hands the recompiled code to Zakuro,
  `build.rs` links `librecomp.a` from the folder prepare names, `Cargo.lock` pins Zakuro and every other crate.
  **The pins are all in `games/smt4/Cargo.toml`**: Zakuro's commit as the dependency's `rev`, 3dsrecomp's under
  `[package.metadata.personarm]`. `games/` (not `src/ctr/`) because it is a Rust program per game, built on the
  player's PC, not part of the C++ build; Apocalypse and Japan get their own folder next to it.
- `src/ctr/prepare.*`: the steps, called by `personarm_ctr prepare`.
- No overrides: the game runs without them. smt4-recomp's overrides (multipliers, easy recruit, widescreen) and its
  alignment overlay and cheats are enhancements, for step 3.

What prepare does, five steps, each skipped on a re-run when its inputs did not change (a key per step in
`<dir>/*.done`; the keys chain, so a new pin or another image redoes what depends on it):

1. checks the image with step 0: title `00040000000E5C00`, decrypted, exheader, ExeFS and `.code` hashes;
2. checks git, Rust (on Windows its GNU toolchain, `stable-x86_64-pc-windows-gnu`, used through `RUSTUP_TOOLCHAIN`
   without changing the default), a 64-bit gcc (on PATH, else winget's WinLibs or MSYS2) and at least 8 GB free;
3. clones 3dsrecomp into `<dir>/3dsrecomp` at the pinned commit and builds it;
4. `3dsrecomp port`: recompiles the game's code into `<dir>/port/code/librecomp.a`;
5. copies `games/smt4` to `<dir>/game` and builds it: `<dir>/target/release/smt4(.exe)`.

Everything is under `<dir>`; it refuses a `<dir>` inside the image's folder or inside the PersonaRM folder. Output
for a UI, one line each: `step n/5 <what>`, `skip n/5 <what>`, `progress n/5 <p>% total <p>%`, `done <program>`;
the tools' own lines are indented by two spaces; errors are `error: <message>` on stderr with exit code 1 (wrong
game, encrypted image, missing Rust GNU toolchain or gcc, not enough space, a full disk during the build).

Run the game: `smt4 <image> --mute --data <save folder>`; `--headless <frames>` runs without a window and prints a
report; Zakuro's `--help` lists the rest.

Measured on the owner's PC (USA image, `--low-priority`): first preparation 12 min 40 s (3dsrecomp 7 s, recompiling 8 min 23 s, the program 4 min); a re-run skips every step
in 0.1 s. `--headless 3600 --mute`: 3600 frames in 4.85 s, 0.07% interpreted. Output folder: 1.8 GB.

Not done here: the launcher (step 2, done since); Linux is untested. prepare looks for `games/smt4` above where
`personarm_ctr` is: the repository in a build, the program folder in a release (step 2).

Done when: one command takes the USA image and produces a program that starts the game's entry point under
Zakuro, with nothing derived from the game in the repository or the release. **Done.**

### Step 2: launcher integration (done)

What the player sees (details in docs/LAUNCHER.md, "Shin Megami Tensei IV"):

- A third library card, **Shin Megami Tensei IV**, badge `3DS`. Its page takes the player's `.3ds` / `.cci`; the
  launcher identifies it with `personarm_ctr info --json` (no second parser in Rust) and says "US release
  (00040000000E5C00)". **Find my discs** also finds 3DS images; SMT IV Japan and both Apocalypse images are listed as
  "not supported yet" and never put in the field.
- **PLAY** the first time runs `personarm_ctr prepare <image> --out <data>/ctr/<title>/build --low-priority` on a
  background thread: a progress bar with the step name and total percent, **Cancel** (kills the process tree), the
  `error:` line in red with the path of `logs/prepare.log`. The UI never blocks. Later PLAYs skip every step.
- Missing tools come from new `missing <git|rust|rust-gnu|gcc>` lines of prepare (all of them at once, not only the
  first). Windows: an **Install** button per tool runs winget / rustup in a visible console, only on click; rustup
  only adds `stable-x86_64-pc-windows-gnu`, never changes the default. Linux: package-manager hints as text.
- Then the program runs through the launcher's watcher (playtime, error report): `smt4 <image> --data
  <data>/ctr/<title>/data`, `--mute` if Settings > Mute is on, `--scale n` from the game page's **Window scale**
  (the runtime has no fullscreen flag: F11 in the game).
- The release zip / tar carries `personarm_ctr(.exe)` and the recipe `games/smt4/` (Cargo.toml, Cargo.lock, build.rs,
  src/main.rs); `check-release-files` keeps the exact list and also names any `code/`, `port/`, `target/`, `3dsrecomp/`
  folder, `.a`/`.lib`/`.o`/`.c` file or `.3ds`/`.cci`/`.cxi` image.

The runtime's own files: with `--data` its saves, cheats, states and log go to `data`, but it keeps
`settings.toml` in `%APPDATA%\zakuro` (Linux `~/.config/zakuro`) whatever `--data` says. The launcher starts the game
with `APPDATA` (Linux `XDG_CONFIG_HOME`) and the working folder set to `<data>/ctr/<title>`, so that file is
`<data>/ctr/<title>/zakuro/settings.toml` and nothing is written to the player's `%APPDATA%\zakuro`.

Measured on the owner's PC (USA image, release folder built with `scripts/package-release.ps1`, launcher data dir
moved with `APPDATA`): **Find my discs** in Downloads found all four 3DS images and the Persona 2 discs in 0.1 s
(`info --json` takes about 0.13 s per image, then cached); a full preparation into the launcher's data dir took
14 min 8 s, a second one skipped every step in 0.07 s; the game through the launcher's watcher with the launcher's
arguments plus `--headless 600`: 600 frames in 0.5 s (0.9 s with start-up), 0.30% interpreted, playtime recorded under
Shin Megami Tensei IV, settings.toml written under the title folder and the real `%APPDATA%\zakuro` untouched.
Data dir after the run: 1.8 GB.

Known gaps: driving the PLAY button was not automated (the preparation was run with the exact command the launcher
builds, and the game with the launcher's arguments); the Install buttons were not clicked (the tools are installed
here), the missing-tools path was checked with a PATH and `RUSTUP_HOME` that hide them; the build folder is per title
(prepare's own keys redo what a different image of the same title changes); the 8 GB free-space check is on the
launcher's data disk (usually C:); Linux untested.

Done when: a player with the USA image goes from the launcher to the title screen without a command line.

### Step 3: our own layer

On top of the runtime: PersonaRM settings, F5 reports, widescreen and other enhancements, as on the
Persona 2 side.

Done when: each of these works in SMT IV USA and is documented.

### Step 4: SMT IV: Apocalypse and Japan

The same pipeline for the other three images measured above.

Done when: each reaches the title screen from the launcher.

## References

- **3dbrew.org**: the hardware and file format documentation (NCSD, NCCH, Extended Header, ExeFS, RomFS,
  kernel capabilities). Step 0 follows it.
- **3dsrecomp** and **Zakuro** (fearkov): see Architecture. Fetched and built on the player's PC, never vendored.
- **smt4-recomp** (Invictus-potens, MIT): the same pipeline for SMT IV; `games/smt4` and the steps of
  `src/ctr/prepare.cpp` are adapted from it (notice in `THIRD_PARTY_NOTICES.md`).
- **Azahar** and **Panda3DS** (both GPL-3.0): 3DS emulators, compatible with our licence; may be used as
  references and, with attribution, as a source of code.
- MHForever (GPL-3.0-or-later) is another project with its own 3DS runtime; we do not use it.
