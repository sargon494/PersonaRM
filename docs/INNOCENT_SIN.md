# Persona 2: Innocent Sin

The second game PersonaRM boots, after *Eternal Punishment*. Status: **boots and plays to the first free
movement**, interpreted and with native code; the boot harness can then change map and start event battles
(the map and battle tours cover every field area, 60 event battles and the main menu), and a memory card save
loads back. The story past the opening has not been played by hand.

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
- Per-game settings and save-state slot files use the serial `SLPS-02100` (`game.SLPS-02100` in
  settings.json, `SLPS-02100.state<N>`), so both images share them. Default memory cards are per image:
  `<save_dir>/SLPS-02100-a031cd51abc89649-1.mcd` (Rev 1) and `SLPS-02100-345e424d62828ac2-1.mcd`
  (translated), because a translated save breaks Rev 1 (below); a card from older builds
  (`SLPS-02100-1.mcd`) is copied to each image's name the first time (docs/SETTINGS.md, `save_dir`). A save state records the image as `<serial>#<boot EXE hash>` (the hash that names
  the native cache), so a state made on one image is refused on the other ("state is for another image of
  SLPS-02100"). States written before this (serial only) still load on any image of their serial, as
  older EP states do.
- Memory card, both images: the game's own save menu writes FILE 1 (`BISLPS-021000`) to a fresh
  `--memcard1` card, and CONTINUE loads it back into the field. Scripts from power-on:
  [is_rev1_save_to_card1.txt](examples/is_rev1_save_to_card1.txt) (Rev 1, with `--warp-map 15 --warp-at 12350`)
  and [is_save_to_card1.txt](examples/is_save_to_card1.txt) (translated, `--warp-map 15 --warp-at 13950`). The
  opening keeps セーブ / Save greyed ("Save disabled" below, confirmed on both images: 1 at the first free
  movement, 0 once the live house's scene has run), so the scripts move to the live house, whose scene ends
  with saving allowed; "セーブが終了しました" / "Saving complete." at ~f16 000 / ~f17 600.
  [is_rev1_continue_from_card1.txt](examples/is_rev1_continue_from_card1.txt) works on both images (title,
  CONTINUE, slot 1, FILE 1): scene mode 1 and F0161 in area 15 by f3 260. Loading rewrites one byte of the
  card (`0x1F80`, the card's write-test frame), nothing in the save.
- Cards across images:
  - a Rev 1 save on the translated image: CONTINUE lists it (the Japanese name shows as `?/?/?`, the
    translation's font has no kana) and loads it into the field (area 15, f3 253). Works.
  - a translated save on Rev 1: **fails**. The file list draws the entry garbled (no name, misplaced
    fields); confirming the load gives 552 address errors (`code 4` at `0x8001A86C`, a GPU primitive-list
    walker reading a misaligned pointer, so the drawing list is corrupt) and a black screen, still in scene
    mode 4 at f4 200; the field is never reached. The translated save holds the English name in the
    translation's text encoding, which Rev 1's text code cannot draw. Hence the per-image default cards:
    with one `save_dir`, `personarm_sdl` on Rev 1 opens its own card, and CONTINUE there answers
    "セーブされたデータがありません" instead of offering the translated save (checked). An explicit
    `--memcard1` / `memcard1` path is still shared as given.

## Engine addresses (boot harness, tours)

IS runs the EP engine: the same game scene loop, the same scene requests, the same FILEPOS loader and a field
overlay with the same 16-case request switch, so each EP address has a twin, found by matching EP's code
instruction for instruction (immediates and call targets aside) and then checked by running it. The translated
image's resident code is shifted by `+0x300` and its game state block by `+0x30D0`; the harness picks the
addresses by the image (`serial#EXE hash`, the save-state id).

Game state block: `0x80078980` (Rev 1) / `0x8007BA50` (translated); EP JP `0x8007D1E8`.

| What | Rev 1 | Translated | EP JP | Confidence | Evidence |
|---|---|---|---|---|---|
| `main` | `0x80022164` | `0x80022464` | `0x80024760` | HIGH | same prologue and init calls |
| Game scene loop | `0x80021118` | `0x80021418` | `0x80023590` | HIGH | 24/24 instructions equal to EP's; the loop reads the scene mode at state `+0x1098` (EP `+0x10B0`) |
| `load_file_by_id` | `0x80024734` | `0x800249D0` | `0x800272D0` | HIGH | same body; logged loads match the files the scenes use (F0161, F0164, F0165) |
| `cd_read_start` (lba, bytes, dest) | `0x800245C8` | `0x80024864` | `0x8002724C` | HIGH | called by the read wrappers with `a3 = 0`; logged reads land where the overlays run |
| Scene mode (u32, `+0x1098`) | `0x80079A18` | `0x8007CAE8` | `0x8007E298` | CONFIRMED | 1 = field (F0161), 0x1002 = battle, as on EP |
| Scene request (id, entry; `+0x10AC`) | `0x80079A2C` | `0x8007CAFC` | `0x8007E2AC` | CONFIRMED | the loop loads the id in slot A and calls the entry |
| Field area id (s16, `+0x1114`) | `0x80079A94` | `0x8007CB64` | `0x8007E33E` | HIGH | the map-change code `0x80027B4C` (translated `0x80027DE8`) reads it and loads row `area` of the table `0x8007E2E8` (translated `0x800813B8`) = `FILEPOS[181 + area]` with the FILEPOS loader; every warp of the tour loads that bank |
| Entry / room word (s16, `+0x1116`) | `0x80079A96` | `0x8007CB66` | `0x8007E340` | MEDIUM | indexes the scene table `0x8006DE90` (8-byte rows) in `0x80027A60`, the twin of EP's; 8 in the first free movement. Not changed by the warp (the area's own script picks its start), not traced further |
| Field request byte (u8, F0161 data) | `0x800D70A8` | `0x800D72F8` | `0x800DE798` | HIGH | F0161's per-frame handler `0x800BB930` (translated `0x800BBB7C`) switches on it (jump table `0x800AB084`, 16 cases); 1..5 request scene `0xA4` (F0164, map change) entry `0x80093134`, 6 requests `0xA5` (F0165, battle transition) entry `0x80094254` |
| Event battle id (u8, `+0x10F1`) | `0x80079A71` | `0x8007CB41` | `0x8007E2F1` | HIGH | the F0161 event function `0x800BCBAC` (translated `0x800BCDF8`) stores it with scene mode 0x1002 and request byte 6, as EP's `0x800BE754` does; the battle overlay (read to `0x800AB000`) indexes a 64-byte table at `0x8010C56C` with it |
| Save disabled (u32, `+0x110C`) | `0x80079A8C` | `0x8007CB5C` | | HIGH | 1 greys セーブ in the main menu (`0x8009BE60` of the menu overlay, also bit `0x200` of `0x8007C880`); set by an event-script opcode (`0x8002B298`, translated `0x8002B534`), cleared when F0161 starts (`0x800AB970` / `0x800AB98C`); watched on both images: 1 at the first free movement, 0 after the live house scene. The opening sets it |

The map change: `--warp-map N` logs `scene request id 0xFFFFFFFF -> 0x000000A4`, `load_file_by_id(164)`, then
`load_file_by_id(161)` (the field reloaded). The battle: `--warp-battle N` logs scene mode `0x1002`, F0165 and a
`cd_read_start` of the battle overlay to `0x800AB000`.

Adding the milestones makes the harness watch the scene words each frame, as it does for EP; the two
new-game scripts still reach the first free movement with them.

## Tours (2026-11-29)

From a state at the first free movement (Rev 1: `is_rev1_new_game_to_field.txt` to f12 350; translated:
`is_new_game_to_field.txt` to f13 950), release build with SDL3:

- **Map tour** ([MAP_TOUR.md](MAP_TOUR.md#innocent-sin-slps-02100)): areas 0-396 on both images, 4:3, 16:9
  and the GPU 4x / 120 Hz pass. No hang, crash or unimplemented BIOS call; both images give the same flags.
  31 areas flagged; none is a GPU renderer bug: 7 are the documented thin-line design (light beams and speed
  lines are GP0 lines, drawn thin on the GPU and as s x s blocks by software 4x), the rest checker artefacts.
- **Battle tour** ([BATTLE_TOUR.md](BATTLE_TOUR.md#innocent-sin-slps-02100)), both images: event battles 1-70
  and the 8 main-menu cases. Valid ids are 1-60 (id 18 unused); native code matches the interpreter in every
  case; no GPU flag; the menus pass. Some battles hit address-error exceptions with the one-member party of
  the opening state: 14 ids on Rev 1, 7 on the translated image (same code sites, shifted by `+0x300`).
- **Memory card**: see "What works".

## What it needed

- **HLE BIOS**: libapi's `_patch_pad` takes the address of `B(5Bh)` from the B0 table and calls `+884h` /
  `+894h` (the real kernel's pad driver start/stop) and zeroes `+594h..+5BFh`. The HLE kernel now has
  `jr ra` at both (the HLE pad needs neither). `A(13h)` setjmp is implemented (the game hooks a setjmp buffer
  as the interrupt exit with `HookEntryInt`; it used to jump to 0), and `A(2Fh)` rand / `A(30h)` srand.
- **Native code**: some overlay functions have stack frames of 4 KB or more, for which Win64 TinyCC calls
  `__chkstk`; the generated DLL now carries TinyCC's own `__chkstk`.
- Gameplay options (text speed, encounters, skip FMV, battle speed) and file mods are keyed by EP serials and stay off ("no patch for disc SLPS-02100"). `--widescreen` is a
  GTE-wide setting, not a disc patch: it applies, and the map tour's 16:9 pass shows no edge step.

## What is missing / unknown

- No gameplay options (text speed, encounters, skip FMV, battle speed) for this disc (each needs its own
  addresses).
- Only the opening hour was played; battles and areas are reached by warps from the opening state, so the
  party, money and story flags are the opening's. The Velvet Room and the later movies are untested.
  `B(14h)` StopPAD is still unimplemented (logged once, harmless so far).
- A card saved on the translated image does not load on Rev 1 (see "Cards across images"); default cards
  are kept per image for that, explicit card paths are not.
- Not compared against a reference emulator (PCSX-Redux) yet; the native code is only checked against the
  interpreter.

## Credits

- [Persona2Recomp](https://github.com/jermspeaks/Persona2Recomp) (GPL-3.0), a static recompilation of
  this game: its `DISC.md` / `disc_probe.json` were the reference for the disc identity (serial, boot EXE,
  load address, entry point), all re-checked on the disc. Nothing from its `generated/` folder was used. Its
  symbol map is still empty, so the engine addresses above were found by matching against EP's code.
- [OpenBIOS](https://github.com/pcsx-redux/nugget/tree/main/openbios/patches) (PCSX-Redux, MIT): its
  `patch_pad_*.c` notes explain the libapi `_patch_pad` kernel patch.
