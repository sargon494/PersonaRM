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

Steps 0-3 below. Since then the owner decided to keep 3dsrecomp and replace Zakuro with our own runtime (step 4,
docs/CTR_RUNTIME.md). Until that is done, the runtime builds on two projects by fearkov, pinned in
`games/smt4/Cargo.toml`, never vendored, with their MIT notices in `THIRD_PARTY_NOTICES.md`. Since milestone 0 of
step 4 the release workflow builds both and the release ships them as programs; before it, steps 1-3 below fetched
and built them on the player's PC (as described there, kept as the history of how it got here):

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
- `games/smt4/overrides/`: the enhancements' C (step 3), passed to `3dsrecomp port --overrides`.

What prepare does, five steps, each skipped on a re-run when its inputs did not change (a key per step in
`<dir>/*.done`; the keys chain, so a new pin or another image redoes what depends on it):

1. checks the image with step 0: title `00040000000E5C00`, decrypted, exheader, ExeFS and `.code` hashes;
2. checks git, Rust (on Windows its GNU toolchain, `stable-x86_64-pc-windows-gnu`, used through `RUSTUP_TOOLCHAIN`
   without changing the default), a 64-bit gcc (on PATH, else winget's WinLibs or MSYS2) and at least 8 GB free;
3. clones 3dsrecomp into `<dir>/3dsrecomp` at the pinned commit and builds it;
4. `3dsrecomp port --overrides games/smt4/overrides`: recompiles the game's code into `<dir>/port/code/librecomp.a`,
   then patches the few generated files the enhancements hook into and puts them back in the archive (step 3);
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

### Step 3: our own layer (done)

What the player sees on the SMT IV page (details in docs/LAUNCHER.md, "Shin Megami Tensei IV"):

- **Screens** (Auto / Top over bottom / Side by side / Big top small bottom / Top screen only; Auto = with widescreen
  Single screen on Native and top screen only on Classic, else top over bottom) and **Internal resolution** (1x-8x, default 3x). With **Widescreen** they are
  the runtime's `layout`, `resolution` and `top_shape` in `settings.toml`. The runtime has no fullscreen-at-start,
  vsync or frame-limit setting, so none is offered (F11 in the game is fullscreen).
- **Enhancements**, all off by default: **Widescreen** Off / 16:9 / 21:9 (the game's own projection made wider, Hor+,
  plus the matching top-screen shape), **EXP** x2/x3/x5 (hero and demons, from battles), **Macca** x2/x3/x5,
  **Easy recruit**. None needs a new preparation to turn on or off.
- **Report a problem**: a zip in the launcher's `logs` folder with the runtime's logs, the game's output,
  `prepare.log`, `settings.toml`, the cheat file and an `about.txt`; never saves, states or game files. Shown in the
  file manager.

How:

- The enhancements are smt4-recomp's (MIT): three overrides in `games/smt4/overrides` (Macca and App Points at
  function entries, the rest as hooks) and five patches of the generated C at instructions that are not function
  entries (`kCodePatches` in `src/ctr/prepare.cpp`, anchored on the instruction comments 3dsrecomp writes, refused
  if the code is not the expected one). Prepare compiles them in always; each hook does nothing until a control byte
  in unused BSS slack (`0x004EFF00`-`0x004EFF05`) is written, and the launcher writes those with cheats that are on.
  So toggling is a runtime change; only the first PLAY after this update re-prepares (the overrides and patches are
  in step 4's key).
- The watcher (`PersonaRM --run`, with `PRM_GAME_HOME`) writes, just before it starts the game, the managed keys of
  `<title>/zakuro/settings.toml` (line-based: other keys, tables and the player's in-game changes are kept) and the
  launcher's named entries of `<title>/data/cheats/<title>.txt` (the player's own cheats are kept). The game's stdout
  now goes to `logs/personarm_sdl.log` with its stderr, so a report has the run's summary.
- No in-game F5 report: the runtime gives the game program only a per-frame overlay hook with its memory, no keys and
  no screenshot, and F5 is its save state; the launcher button is the report.

Measured on the owner's PC (USA image, launcher data dir moved to `D:` with `APPDATA` / `LOCALAPPDATA`, step 2's
build copied in): the preparation redid steps 4 and 5 for the overrides in 12 min 6 s (3 overrides, 4 files
patched); a re-run skipped every step in 0.09 s. Then the game through the watcher with `--mute --headless 600`
(about 1 s each including start-up), 600 frames every time, 0.30% interpreted, no warnings:

| Run | 600 frames in | `settings.toml` | cheats on |
|---|---|---|---|
| defaults | 0.63 s | `layout = "stacked"`, `top_shape = "console"`, `resolution = 3` | none |
| widescreen 16:9 | 0.46 s | `top_only`, `wide16x9`, 3 | Widescreen 16:9 |
| EXP x3 | 0.55 s | `stacked`, `console`, 3 | Hero EXP x3, Demon EXP x3 |
| Macca x5 | 0.46 s | `stacked`, `console`, 3 | Macca x5 |
| easy recruit | 0.46 s | `stacked`, `console`, 3 | Easy Recruit |
| all on, 21:9, side by side, 2x | 0.34 s | `side_by_side`, `wide21x9`, 2 | 5 |
| all off again | 0.46 s | `stacked`, `console`, 3 | none (the launcher's entries removed) |

The runtime's own keys (`console_id`, `scale`, keys...) stayed as it wrote them; the player's real `%APPDATA%\zakuro`
and Persona 2 settings were untouched.

Gaps: 600 headless frames stay at the title screen, so the hooks were checked to be compiled and linked
(`smt4_widen_aspect`, `smt4_boost_exp`, `smt4_boost_demon_exp`, `smt4_talk_debug` in the program) and their cheats to
load and run, not seen in play (a battle, a negotiation, a wider 3D scene); they are upstream's code at the same
recompiler commit. Not taken: App Points multipliers, the alignment display and notices, the other upstream cheats,
the runtime's built-in 60 FPS code (it runs the whole game twice as fast). The GUI was not driven (the watcher path
was run with the launcher's arguments). Linux untested.

Done when: each of these works in SMT IV USA and is documented. **Done** (with the gap above).

### Step 4: our own runtime, and a first PLAY without the wait (designed)

Decided by the owner: keep 3dsrecomp, replace Zakuro with a C++ runtime in `src/ctr/`, and no 13-minute first PLAY.
The measured study and the plan are in **docs/CTR_RUNTIME.md**: TinyCC compiles SMT IV's generated C in 2-6 s
instead of gcc's 8 minutes (image to DLL in 9.6 s in all), 3dsrecomp ships prebuilt, so players need no Rust or gcc; then the runtime replaces Zakuro
piece by piece, each compared with it (svc/service traces, frames), first milestone of the runtime = the title screen.

**Milestone 0 is done** (docs/CTR_RUNTIME.md, "Milestone 0: done"): the release ships the recompiler and a prebuilt
runtime program, `personarm_ctr prepare` writes the C with the first and compiles it in-process with libtcc into a
library the second loads (`--recompiled`), and the launcher has nothing to install. First PLAY 14-15.5 s on the owner's
PC (was about 13 minutes), later PLAYs 0.1 s, 151 MB on disk (was 1.8 GB), the same frames. Steps 1 and 2 above
describe the pipeline before it.

**Milestone 1 has its first part** (docs/CTR_RUNTIME.md, "Milestone 1, first part"): `src/ctr/runtime` loads the
prepared library and runs SMT IV headless (`personarm_ctr run`) through the kernel and the title-screen services, 600
frames with the same service calls as Zakuro.

**Milestone 2 has its first part** (docs/CTR_RUNTIME.md, "Milestone 2, first part"): our own ARM11 interpreter (ARM,
Thumb, VFPv2) runs the code 3dsrecomp did not find, so the library `prepare` makes with no hints runs those 600 frames
in 0.6 s with the same service calls as Zakuro (614,669 instructions interpreted). Next: the GPU and audio parts of
milestone 1.

**Milestone 5 has its first part** (docs/CTR_IO.md): input (script, keyboard, gamepads) and save data on disk, in Zakuro's layout.
The launcher's switch-over has started: SMT IV's page has **Engine: Classic / Native (new)** (default Classic), and
Native runs `personarm_ctr run ... --window` with the same preparation and save folder (docs/LAUNCHER.md). The screens
(layout, widescreen shape, fullscreen), volume and every enhancement now work on Native from the same settings and
cheat files (docs/CTR_RUNTIME.md, "Settings and enhancements on Native"). Left for the switch: internal resolution,
then Native as the default.

Audio: the DSP at a high level (voices, mixes, output to SDL), docs/CTR_AUDIO.md.

**Milestone 3 has its first part** (docs/CTR_GPU.md): a software PICA200 draws both screens in `personarm_ctr run --window` / `--dump-frame`.

**Past the title menu** (docs/CTR_RUNTIME.md, "Past the title menu"): New Game, naming the hero on the game's
keyboard, the movie and the opening dream's walkable scenes (burning Tokyo, the desert) run on our runtime, with
lighting and fog. Next: the village, the first battle and saving.

For milestone 3 (GPU for play): texture replacement reads the Citra/Azahar custom texture pack format (PNG files named
by the texture hash, `pack.json`), so the community HD packs for SMT IV work when the player installs one; we never
ship or download packs. Written: `personarm_ctr run --textures <dir>` (default `<data>/load/textures`) and
`--dump-textures <dir>`, both hashes, docs/CTR_GPU.md "Texture packs".

Shadow passes, shadow textures and cube maps are drawn by both renderers (docs/CTR_GPU.md, "Shadows and cube
maps"): no command SMT IV sends in the field areas or the first battles is left unimplemented. Mipmaps and the
minification filter too (docs/CTR_GPU.md, "Mipmaps and the min filter"): distant textures no longer shimmer.

Done when: SMT IV USA plays from the launcher on our runtime, with a first PLAY under a minute and no Rust project in
the release.

### Step 5: SMT IV: Apocalypse and Japan

The same pipeline for the other three images measured above.

What changed:

- **prepare** takes the four title ids (`kCtrTitles`, `src/ctr/prepare.h`): SMT IV USA `00040000000E5C00` and Japan
  `0004000000088A00`, IV: Apocalypse USA `000400000019A200` and Europe `00040000001A6B00`. Only the USA SMT IV gets the
  enhancements: `games/smt4/overrides` and the code patches hook into its addresses, so the others are recompiled
  without `--overrides` and without the patches. The cache key already holds the title id; hints and the rest are the
  same, so nothing per game was needed beyond the table (no `games/` folder of their own).
- **Native runtime**, two gaps IV: Apocalypse hit before its first frame: it is built for kernel 2.50, and from
  kernel 2.44 the linear heap is at `0x30000000` instead of `0x14000000` (`Runtime::linear_base`, set by `Load` from
  the exheader); it asks where with `svcGetProcessInfo` type 20 (svc `0x2B`, now done for types 0, 2 and 20). It
  opens `APT:A` rather than `APT:U` (the same commands). Japan needed nothing.
- **Launcher**: SMT IV's card takes the US or the Japanese image in its one image field; a fourth card,
  **Shin Megami Tensei IV: Apocalypse**, takes the US or the European one. The image's title id picks the title's
  folder (`ctr/<title>`: its prepared code and saves, `ctr_image_title`); an older `launcher.json` gets the new card and
  SMT IV's Japanese id (`add_new_games`). The Enhancements section says they are for the US SMT IV only on the others;
  the in-game menu names the title and hides them too.

Measured on the owner's PC (headless, `--fixed-clock --mute`, software renderer, A pressed through the boot notices,
then UP and A on the title menu and A every 60 frames):

| image | prepare (first time) | C written | Native |
|---|---|---|---|
| SMT IV Japan | 25 s | 196 MiB, 174 files | save data formatted, notice, title menu (~1,700), New Game, the dream, name entry on the Japanese keyboard (~6,500) |
| IV: Apocalypse USA | 54 s | 300 MiB, 270 files | title menu (~1,900), New Game, difficulty, the opening movie with subtitles, "2038 A.D. Tokyo" (~7,500) |
| IV: Apocalypse Europe | 85 s | 300 MiB, 268 files | the same frames as USA |

The first runs noted 55 (Japan) and 158-163 (Apocalypse) entry points for the hints; after one more prepare with them
IV: Apocalypse USA interprets 5.3 million instructions instead of 9.5 million over the same 7,500 frames and notes no
new one. Classic (the shipped game program) runs Japan and Apocalypse USA's libraries 2,400 frames headless as well.
The USA SMT IV is unchanged (prepare applies the same 5 patches; the same title menu frames).

Not done: the enhancements for the other three (their addresses differ; widescreen and the multipliers would need
their own patches); the launcher's "about 15 s" is the US SMT IV's time, IV: Apocalypse takes about a minute; the
title menu's "Import SMTIV Save" of IV: Apocalypse was not tried. Japan was not played past its opening.

**IV: Apocalypse USA, played on the Native runtime** (headless, `--fixed-clock`), from New Game to the end of the
quest Deliver Food: Kinshicho, the Hunter Association, the shop, two battles won and one lost in Kinshi Park, the field
menus, a save in the game's own menu and its load from boot. No crash or hang. One fault: a command list was followed
for 256 jumps only and the rest dropped without a word, so Kinshi Park had no ground, trees or hero's head on both
renderers; `Pica::RunList` now follows 65,536. A second prepare with the hints takes the shop from 4.25 million
interpreted instructions to none. The fusion menu opens; no fusion was made (one demon in stock).

Done when: each reaches the title screen from the launcher. **Done on Native headless; from the launcher not yet
played by the owner. Shipped as a Native-engine preview in v0.4.2.**

## References

- **3dbrew.org**: the hardware and file format documentation (NCSD, NCCH, Extended Header, ExeFS, RomFS,
  kernel capabilities). Step 0 follows it.
- **3dsrecomp** and **Zakuro** (fearkov): see Architecture. Fetched and built on the player's PC, never vendored.
- **smt4-recomp** (Invictus-potens, MIT): the same pipeline for SMT IV; `games/smt4` and the steps of
  `src/ctr/prepare.cpp` are adapted from it (notice in `THIRD_PARTY_NOTICES.md`).
- **Azahar** and **Panda3DS** (both GPL-3.0): 3DS emulators, compatible with our licence; may be used as
  references and, with attribution, as a source of code.
- MHForever (GPL-3.0-or-later) is another project with its own 3DS runtime; we do not use it.
