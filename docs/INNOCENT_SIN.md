# Persona 2: Innocent Sin

The second game PersonaRM boots, after *Eternal Punishment*. Status: **boots and plays to the first free
movement**, interpreted and with native code; everything past that point is untested.

| | |
|---|---|
| Disc | *Persona 2: Tsumi - Innocent Sin* (Japan), one disc, serial **SLPS-02100** |
| Boot file | `SLPS_021.00` (PS-X EXE at `0x80010000`, entry `0x8003C9B0`, stack `0x801FFFF0`) |
| Files | the ISO lists only `SYSTEM.CNF`, the EXE, `FILEPOS.DAT` and a PDF; the game data is reached through `FILEPOS.DAT` (1 144 entries, the same format as EP) |
| Image formats | `.cue`/`.bin` or `.chd` (read through libchdr; see below) |
| Checked with | a `.chd` of the disc with the fan English translation applied (it still boots as SLPS-02100 and shows the translators' notice first) |

## What works

- `personarm --boot <disc>` and `personarm_sdl <disc>`: opening movie (XA audio and MDEC video), title
  screen, NEW GAME, the opening scene at Seven Sisters High, name entry, dialogue, and the first free
  movement behind the school (about frame 13 600 with the script below), with sound.
- Input script: [examples/is_new_game_to_field.txt](examples/is_new_game_to_field.txt), from power-on:
  `personarm --boot <disc> --input-script docs/examples/is_new_game_to_field.txt --max-frames 14400`.
- Native code: `personarm_native <disc>` builds 50 modules / 9 063 functions (resident + 49 overlays found by
  `FILEPOS.DAT` LBA, since the ISO does not list them). With the script above, interpreter and native code
  end with identical RAM and 24/24 identical frames (every 600 frames to 14 400); 55.9 frames/s
  interpreted, 103.6 with TinyCC (headless `--boot`).
- Launcher: a library entry next to EP, found by its serial (Find my discs, Browse). It has a Japanese disc
  field only, and boots that disc whatever the Language setting is.
- Save states, memory cards and per-game settings use the serial `SLPS-02100` (`game.SLPS-02100` in
  settings.json).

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
- A plain (untranslated) Japanese image has not been tried; it should behave the same, the code is the
  same disc.

## Credits

- [Persona2Recomp](https://github.com/jermspeaks/Persona2Recomp) (GPL-3.0), a static recompilation of
  this game: its `DISC.md` / `disc_probe.json` were the reference for the disc identity (serial, boot EXE,
  load address, entry point), all re-checked on the disc. Nothing from its `generated/` folder was used.
- [OpenBIOS](https://github.com/pcsx-redux/nugget/tree/main/openbios/patches) (PCSX-Redux, MIT): its
  `patch_pad_*.c` notes explain the libapi `_patch_pad` kernel patch.
