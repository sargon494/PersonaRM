# Persona 2: Innocent Sin

The second game PersonaRM boots, after *Eternal Punishment*. Status: **boots and plays to the first free
movement**, interpreted and with native code; everything past that point is untested.

| | |
|---|---|
| Disc | *Persona 2: Tsumi - Innocent Sin* (Japan), one disc, serial **SLPS-02100** |
| Boot file | `SLPS_021.00` (PS-X EXE at `0x80010000`, stack `0x801FFFF0`) |
| Files | the game data is reached through `FILEPOS.DAT` (1 144 entries, the same format as EP) |
| Image formats | `.cue`/`.bin` or `.chd` (read through libchdr) |

Two images were tested. Both identify as SLPS-02100, but their boot EXEs differ, so each gets its own
native code cache (`<cache>/SLPS_021.00-<exe hash>`):

| Image | Boot EXE | ISO directory | Native code | Input script |
|---|---|---|---|---|
| Redump "(Japan) (Rev 1)", `.cue`/`.bin`, untranslated | entry `0x8003C504`, hash `a031cd51abc89649` | 1 148 files | 50 modules / 8 930 functions | [is_rev1_new_game_to_field.txt](examples/is_rev1_new_game_to_field.txt) |
| `.chd` with the fan English translation applied (shows the translators' notice first) | entry `0x8003C9B0`, hash `345e424d62828ac2` | only `SYSTEM.CNF`, the EXE, `FILEPOS.DAT`, a PDF | 50 modules / 9 063 functions | [is_new_game_to_field.txt](examples/is_new_game_to_field.txt) |

The two scripts differ only around the name entry: Rev 1 shows the Japanese one earlier (about f8 800) with
six menu items, the translated image an English one with two.

## What works

- `personarm --boot <disc>` and `personarm_sdl <disc>`, on both images: opening movie (XA audio and MDEC
  video), title screen, NEW GAME, the opening scene at Seven Sisters High, name entry, dialogue, and the
  first free movement behind the school (about frame 11 600 on Rev 1, 13 600 on the translated image),
  with sound.
- Input scripts, from power-on (see the table): `personarm --boot <disc> --input-script <script> --max-frames N`
  (N is in the script's first line).
- Native code: `personarm_native <disc>` builds the resident EXE plus 49 overlays (on the translated image
  they are found by `FILEPOS.DAT` LBA, since its ISO does not list them). Interpreter and native code end
  with identical RAM and identical frames on both: Rev 1 32/32 frames every 400 to f12 800 (49.7 frames/s interpreted, 73.6 with TinyCC), translated image 24/24 frames
  every 600 to f14 400 (55.9 frames/s interpreted, 103.6 with TinyCC, headless `--boot`).
- Launcher: a library entry next to EP, found by its serial (Find my discs, Browse). It has a Japanese disc
  field only, and boots that disc whatever the Language setting is.
- Memory cards, per-game settings and save-state slot files use the serial `SLPS-02100` (`game.SLPS-02100`
  in settings.json, `SLPS-02100.state<N>`), so both images share them; memory card saves are presumably
  compatible (untested). A save state records the image as `<serial>#<boot EXE hash>` (the hash that names
  the native cache), so a state made on one image is refused on the other ("state is for another image of
  SLPS-02100"). States written before this (serial only) still load on any image of their serial, as
  older EP states do.

## What it needed

- **HLE BIOS**: libapi's `_patch_pad` takes the address of `B(5Bh)` from the B0 table and calls `+884h` /
  `+894h` (the real kernel's pad driver start/stop) and zeroes `+594h..+5BFh`. The HLE kernel now has
  `jr ra` at both (the HLE pad needs neither). `A(13h)` setjmp is implemented (the game hooks a setjmp buffer
  as the interrupt exit with `HookEntryInt`; it used to jump to 0), and `A(2Fh)` rand / `A(30h)` srand.
- **Native code**: some overlay functions have stack frames of 4 KB or more, for which Win64 TinyCC calls
  `__chkstk`; the generated DLL now carries TinyCC's own `__chkstk`.
- Nothing written for EP applies to it: gameplay options (text speed, encounters, skip FMV, battle speed),
  file mods and the `--warp-map` / milestone addresses of the boot harness are keyed by EP serials and stay
  off ("no patch for disc SLPS-02100"). `--widescreen` is a GTE-wide setting, not a disc patch: it applies,
  but has not been looked at on this game.

## What is missing / unknown

- No gameplay options, map warp or boot milestones for this disc (each needs its own addresses).
- Only the opening hour was run; battles, the Velvet Room, saving to a memory card and the later movies are
  untested. `B(14h)` StopPAD is still unimplemented (logged once, harmless so far).
- Not compared against a reference emulator (PCSX-Redux) yet; the native code is only checked against the
  interpreter.

## Credits

- [Persona2Recomp](https://github.com/jermspeaks/Persona2Recomp) (GPL-3.0), a static recompilation of
  this game: its `DISC.md` / `disc_probe.json` were the reference for the disc identity (serial, boot EXE,
  load address, entry point), all re-checked on the disc. Nothing from its `generated/` folder was used.
- [OpenBIOS](https://github.com/pcsx-redux/nugget/tree/main/openbios/patches) (PCSX-Redux, MIT): its
  `patch_pad_*.c` notes explain the libapi `_patch_pad` kernel patch.
