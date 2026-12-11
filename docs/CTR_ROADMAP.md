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

Not checked yet (guesses until step 1): how 3dsrecomp and Zakuro are built and driven, what they need as
input, and how far they run SMT IV today.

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

### Step 1: build pipeline

Fetch 3dsrecomp and Zakuro at pinned commits (like `cmake/TinyCC.cmake` does for TinyCC), recompile the
player's own copy on their PC, write the results to a data folder outside the repository (on the owner's
machine, under `D:\PersonaRM-scratch`), and build the game program. SMT IV USA first.

Done when: one command takes the USA image and produces a program that starts the game's entry point under
Zakuro, with nothing derived from the game in the repository or the release.

### Step 2: launcher integration

SMT IV listed next to Persona 2; picking the image identifies it with step 0; the first run prepares the
native code with a progress bar (as docs/NATIVE_CODE.md does for Persona 2); settings; saves in the
PersonaRM save folder.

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
- **3dsrecomp** and **Zakuro** (fearkov): see Architecture. This step uses no code from either.
- **Azahar** and **Panda3DS** (both GPL-3.0): 3DS emulators, compatible with our licence; may be used as
  references and, with attribution, as a source of code.
- MHForever (GPL-3.0-or-later) is another project with its own 3DS runtime; we do not use it.
