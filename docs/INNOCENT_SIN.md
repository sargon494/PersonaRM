# Persona 2: Innocent Sin

The second game PersonaRM boots, after *Eternal Punishment*. Status: **boots and plays to the first free
movement**, interpreted and with native code; the boot harness can then change map and start event battles
(the map and battle tours cover every field area, 60 event battles and the main menu), and a memory card save
loads back. The story was then played by input script, with the game's own logic, through Sumaru Prison, the
Hirasaka shops, the rumor system and the Velvet Room, and through the whole Seven Sisters High dungeon and its
boss to the open city map (translated image, "Story played" below).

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
- **Re-run after the 16:9 fixes (2026-12-04)**: the map tour gives the same flags and every 4:3 and 16:9 frame
  is byte-identical on both images; the battle tour is identical at 4:3. The battle tour at 16:9
  (`--widescreen 16:9`) gives the 4:3 flags, and native code matches the interpreter.
- **Reference comparison (G1), Rev 1**: matches PCSX-Redux (SCPH-1001 BIOS) at event level up to the 7th overlay
  load: the same BIOS calls, 7/7 file loads, 8/8 disc reads, and the overlays are byte-identical in RAM. The
  differences are the same as on EP (BIOS polling, a leftover InitHeap register, timing). The translated image
  was not compared.

## Gameplay options

Text speed, encounter rate, skip movies and battle speed work as on EP (docs/SETTINGS.md: `game.SLPS-02100.*`,
`personarm_sdl --text-speed/--encounters/--skip-fmv/--battle-speed`, F1-F4, the launcher's Innocent Sin page). The
patches are chosen by image (`serial#boot EXE hash`), never by serial alone, and each keeps its expected-bytes guard,
so an unknown image of SLPS-02100 runs untouched ("no patch for disc"). Each site was found by matching EP's code
(`src/engine/gameplay_patches.cpp`); the overlays sit at the same addresses on both images, the resident code and
data move by `+0x300` / `+0x30D0` as elsewhere.

| Option | Rev 1 | Translated | What is patched |
|---|---|---|---|
| `text_speed` | store `0x8001B358`, global `0x80078184` | `0x8001B658`, `0x8007B254` | text_init (`0x8001B334` / `0x8001B634`, EP's `0x8001C678`) keeps the per-glyph delay at `gp+0xC4` (`sw a2,0xc4(gp)`; gp `0x800780C0` / `0x8007B190`); the window create copies it to `+0x2A`. The game's value is 2; fast and instant write 1 after each store (never 0: the game divides by it while a button is held) |
| `encounter_rate` | F92 `0x800AB930`, 25 words | same | F92 is the dungeon field (scene mode 0; F161 is the town field, F1 the battle overlay). Its step loads the distance walked (`lhu v1` at `+0x04`), halves it when bit 30 of `0x8007C8EC` (`0x8007F9BC`) is set, doubles it on bit 31, then calls the roll `0x80016E48` (`0x80017148`; accumulator at state `+0x10E4`, a roll each 512 units, gated by bit `0x400` of `0x8007C8A0` / `0x8007F970`). None: `addu v1,zero,zero` at `+0x04`. Reduced: `sra 18` at `+0x30`, `bltz` at `+0x34`, `srl v1,v1,1` at `+0x40`, i.e. half on all three paths. Scripted encounters (`+0x44`, v1 = 0x7FFF) and F1's own rolls are untouched |
| `skip_fmv` | F137 `0x80093B10` (guard `0x80093AF4`, 24 words) | same (pad bytes `0x80080D18` instead of `0x8007DC48`) | play_movie `0x800939FC` (movie id, skip mode): 1 Start, 2 Cross, 3 any button; mode 0 jumps past the checks. Words 0-3 become `bnez s4,0x80093B6C; nop; j 0x80093B64; nop`: until the movie is stopped (s4, set by the skip exit and the end), take the skip exit, so every movie ends on its first frame |
| `battle_speed` | scene mode `0x80079A18` | `0x8007CAE8` | host only (no patch); mode `& 0xFF == 2` (0x1002 in battle) |

Measured (release build, from the first-free-movement states `r1_field.state` f12350 / `tr_field.state` f13950 and,
for text, a state at f2300 of the new-game scripts):

| Option | Rev 1 | Translated |
|---|---|---|
| text speed: first dialogue line ("……?", f3291) complete after the box appears (before the window flags below) | normal 22, fast 12, instant 4 frames | normal 20, fast 4, instant 2 frames |
| encounters: dungeon 0 (Seven Sisters High 4F, entered as the event `0x800BCA7C` does, encounters switched on with the `0x400` flag), walking in circles | step total after 950 frames 6000 / 3000 / 0; first random battle after 1 007 / 2 423 walking frames; none: no battle in 9 750 frames | 6576 / 3288 / 0 after 1 000 frames; first battle after 1 097 / 1 325 frames; none: no battle in 9 750 frames |
| encounters, flag paths (Rev 1) | bit 30: 3000 -> 1500; bit 31: doubled (a battle at 514 frames) -> 6000 (x1) | |
| skip movies: movie 0x13 in mode 0 (the event `0x800BED84`), Start at +150 | off: Start ignored, 842 frames; on (until v0.3.7: ends at Start), 142 frames | the same, 842 -> 142 |
| skip movies, automatic (Rev 1, power-on, no input) | off: intro movie until f1105, title then; on: the intro ends at once, title loads at f236 | |
| battle speed: event battle 2, 1 000 frames from its start in `personarm_sdl`, native code | x1 17.2 s, x2 9.1 s, x3 8.1 s (host-bound); last picture identical; the field stays at normal speed | x1 17.2 s, x2 9.1 s, x3 8.2 s; identical picture |

The opening movies (the logos at f18 and the intro at f1152) play in mode 3, any button, so they were skippable
already; mode 0 is for story movies started by field events. Interpreter and native code (`personarm_native` of this
build, `--recomp`) end with identical RAM and identical dumped frames for each patch on each image (encounters
none and reduced, 12-13 frames each; text fast and instant, 1 100 frames each; skip movies, 22 frames). As on EP, a
patched overlay (F92, F137) fails its code hash and runs interpreted; text speed only writes data, so all code
stays native.

### Widescreen (16:9)

Checked on Rev 1 (first free movement, the live house (area 15), dungeon 0, event battle 2; 4:3 and 16:9 side by
side). The 3D view widens with no edge step; field characters keep their shape and place; the battle's 2D
dialogue box and Joker's portrait are centred at 4:3. Two 2D layers were misplaced; both are fixed (fix/is-widescreen,
both images, docs/WIDESCREEN.md):

- **dungeon compass** (F92, top right): the ring is drawn right after the floor (EP draws it after its vignette), so
  it was taken for a character sprite and kept its own place, while the untextured player marker inside it was HUD
  and pulled toward the centre (the ring's west edge). An opaque untextured polygon inside the sprite just drawn now
  makes that texture HUD: from the next frame the whole compass is squeezed with the HUD, as on EP.
- **event battle 2 dialogue, later pages** (f14900-15300 with Circle pressed every 40 frames): after the 3D the game
  draws into a texture (drawing area x 896), then sets its screen area again for the HUD. That second drawing
  environment counted as a new frame, so the box, text and portrait were background (full width). A drawing
  environment that returns to the area of the frame's 3D before the next VBlank no longer starts a frame. Joker's
  summon effect, drawn in the same part, is now squeezed toward the centre (4:3 proportions) instead of stretched.

The dungeon's location box is squeezed like other HUD text: at 1x its glyphs lose a pixel column in four (as on EP,
docs/WIDESCREEN.md). Not fixed.

- **battle characters during a Persona summon**: after the dialogue fix, the characters redrawn after the summon's
  render-to-texture were taken for HUD and squeezed a second time, toward the centre and away from their shadows.
  A texture drawn as background in the last frames, over a shadow, and never used as HUD in an ordinary frame
  now stays background there. The dialogue box, status panel and summon effect stay squeezed.

## What it needed

- **HLE BIOS**: libapi's `_patch_pad` takes the address of `B(5Bh)` from the B0 table and calls `+884h` /
  `+894h` (the real kernel's pad driver start/stop) and zeroes `+594h..+5BFh`. The HLE kernel now has
  `jr ra` at both (the HLE pad needs neither). `A(13h)` setjmp is implemented (the game hooks a setjmp buffer
  as the interrupt exit with `HookEntryInt`; it used to jump to 0), and `A(2Fh)` rand / `A(30h)` srand.
  `A(3Fh)` printf logs its format string (libgpu's ResetGraph prints `ResetGraph:jtb=%08x,env=%08x` at each scene change; it was reported as
  unimplemented, with the same v0 = 0).
- **Native code**: some overlay functions have stack frames of 4 KB or more, for which Win64 TinyCC calls
  `__chkstk`; the generated DLL now carries TinyCC's own `__chkstk`.
- Gameplay options: their own patch sites per image (below). File mods are still keyed by EP serials and stay
  off. `--widescreen` is a GTE-wide setting, not a disc patch: it applies, and the map tour's 16:9 pass shows no
  edge step (2D layers: below).

## Story played (2026-11-30)

Played by input script on the translated image, with the game's own logic (no warp, no poke) from power-on to
free movement in Sumaru Prison, f95 000 (about 26 minutes of game time):
[is_tr_story_to_prison.txt](examples/is_tr_story_to_prison.txt). The script's header lists the frames of each
step. What the opening asks for (the PS1 order differs from the PSP remake's guides):

1. The back door at the bike racks opens with circle while facing it (up, then circle); the school is a dungeon
   field (F92, compass and auto-map on triangle) even before the Joker scene.
2. Saeko is never where the students say. The talks that move the story: the boy in the 1F main entrance hall,
   the girl in the 2F west corridor, the student by the 3F west stairway, then out through the glass door at the
   1F west end into the courtyard (F161, area 259): Principal Hanya by the statue, back to the boy ("she went
   into the courtyard"), out again to Professor Ideal by the fountain (talk twice), back to the boy ("headed to
   the parking lot"), then the bike racks door: Saeko's scene starts at once.
3. From there the story runs by itself with circle: Lisa, the motorcycle movie, Eikichi's band in the prison, the
   Persona awakening and first battle, the Persona movie, Philemon's room, the Joker game and the Joker battle,
   then free movement in the prison.

Talking needs the right facing: walk 12 frames into the person, then circle within ~15 frames; a circle with
nobody in front plays Tatsuya's lighter animation. A circle pressed on the last page closes the talk and the
next one starts it again, so each talk's circles stop at its last page.

Checked on this segment (release build, headless `--boot`):

| Check | Result |
|---|---|
| Errors in the log | none; no exception, no unimplemented call apart from `B(14h)` StopPAD (logged once, now implemented). `A(3Fh)` printf (libgpu's `ResetGraph:jtb=...` line) is now handled: it logs the format string, v0 = 0 as before |
| Native code (`personarm_native`, 50 modules, `--recomp`) vs interpreter | f13 950-34 600 (the school talks and the courtyard): RAM and 52/52 frames identical, 70.4 frames/s interpreted, 104.8 native; f34 600-95 000 (scenes, both movies, both battles, Philemon's room): RAM and 61/61 frames identical, 63.5 frames/s interpreted, 109.5 native |
| Movies | scene mode 9 / F137: the ride f52 703-53 185 (482 frames), the Persona movie f65 788-68 144; pictures decoded (MDEC) |
| Sound | `--dump-audio` f46 000-54 000: every second non-silent (RMS 1 600-2 700 of 32 767) through the scenes and the ride movie |
| Battles | the two story battles (F165, scene mode 0x1002) run to their end and the field comes back (F161) |
| Memory card | courtyard, saving allowed (`+0x110C` = 0): Save, slot 1, FILE 1, "Saving complete." (play time 00:09:08), [is_tr_save_courtyard_to_card1.txt](examples/is_tr_save_courtyard_to_card1.txt); a fresh boot with [is_rev1_continue_from_card1.txt](examples/is_rev1_continue_from_card1.txt) loads it into the courtyard (area 259, F161) by f3 262. In the prison the game greys Save itself (`+0x110C` = 1) |
| The committed scripts from power-on | `is_tr_story_to_prison.txt` (native code) ends at f95 000 with the same cycle count and RAM as the segment runs; `is_tr_save_courtyard_to_card1.txt` writes FILE 1 and the continue script loads it into area 259 |

Rev 1: the same inputs shifted by the opening's 1 600 frames go through the back door into the school (F92 at
f12 906) and up to 2F, then fall out of step (the Japanese text pages close at other frames, so a circle meant to
close a talk opens it again). Rev 1 past the school's first talk is not played: the input-script format has only
fixed frames, so following the Japanese text would mean retiming every talk by hand (or a new "wait for" line).

### Prison to the first dungeon (2026-12-04)

[is_tr_prison_to_school_dungeon.txt](examples/is_tr_prison_to_school_dungeon.txt) continues from a state at f95 000
of the first script to f192 000 (its header lists the steps). Found on the way:

- The prison's spiral staircase is not the way out: walk down past the bar to the left of the stairs (Eikichi's
  scene with Hanaji starts by itself, they decide to look for weapons), then take the iron stairs by the counter up to the door under the green exit sign, standing
  on the landing facing it and pressing circle while walking up into it. It opens the Hirasaka map (F1119, scene
  mode 3).
- Map screens: the d-pad moves the marker between places, circle enters; a shop list opens on Kameya Alley.
  Ramen Shiraishi, the Kuzunoha Detective Agency (spreading the first rumor costs nothing), Ramen Shiraishi again
  for the weapons, the Velvet Room (Igor, Belladonna, the Demon Artist; Summon lists the Tangu card but says
  "Cannot summon", no tarot cards yet, as the game intends), then Hirasaka's exit to the Sumaru City map, Rengedai,
  Seven Sisters High.
- Some exits are small: the agency's door needed a random walk to find (the script keeps the walk that worked).

| Check (f95 000-192 000) | Result |
|---|---|
| Errors in the log | none: no exception, no unimplemented call |
| Movies | the clock tower movie (scene mode 9, F137) at f173 570 |
| Sound | `--dump-audio` in the Velvet Room (f167 000-169 000) and the first random battle (f186 200-189 000): every second non-silent (RMS 950-6 900) |
| Random battle | the first encounter in the dungeon (F92 -> F94 battle, scene mode 0x1002) at f185 654: Dorminer, won with the default "Start battle" (EXP 3, 270 yen), back in the dungeon at f189 045 |
| Native code vs interpreter | f95 000-192 000 in one run each: RAM and 97/97 frames identical, 83.4 frames/s interpreted, 182.1 native |
| Memory card | in the dungeon, 1F main entrance: Save, slot 1, FILE 1, "Saving complete." (play time 00:53:08), [is_tr_save_school_dungeon_to_card1.txt](examples/is_tr_save_school_dungeon_to_card1.txt); a fresh boot with `is_rev1_continue_from_card1.txt` loads it straight into the dungeon (F92, scene mode 0) by f3 330, and walking there starts a random battle |
| The script in one run | from the f95 000 state, one run of the committed script ends at f192 000 with the same cycle count and RAM as the chain of segment states |

### The Seven Sisters High dungeon and its boss (2026-12-07)

Played on from f192 000 on the translated image, driven frame by frame from outside (no committed script: it needs
the pokes below). The story ran on its own logic, with no warp and no story flag set:

| Frame | Step |
|---|---|
| f196 400-204 700 | 3F Principal's Office (area 8): Maya and Yukino, the demon battle (won with the default commands) |
| f215 700-247 500 | the seven emblem clocks in the classrooms |
| f252 350-267 900 | Faculty Room (area 10): Saeko, three more clocks, the announcement, the hint about the janitor |
| f282 400-286 630 | Janitor's Room (area 11): the clock tower key |
| f293 034-301 900 | 4F clock tower (area 12): Principal Hanya. The two-tile door opens only from its middle |
| f326 218-332 682 | the tower falls (area 13), the student's question, free movement on 4F |
| f337 600 | out of the main entrance to the Rengedai map; Hirasaka and Yumezaki are open |
| f340 200-344 864 | Velvet Room (area 296): a Persona of the Magician arcana summoned with 64 tarot cards |

Losing to Hanya works too: Philemon's game over scene (area 214), then the title screen (scene mode 4). The level-up
screen after the win waits until all points are spent and the question is answered with left (yes); circle alone
loops there, as the game intends.

Shortcuts: `encounter_rate` none (poked once at f192 000: a state saved with F92 already loaded keeps the old code
until the overlay loads again) and `text_speed` fast; in the Hanya battle the party's HP 999 and one attack stat 60
(it had skipped every random battle); in the Velvet Room 200 Magician cards (u16 `0x8007F7B6`, MEDIUM) and the
summon screen's level limit 11 -> 20 (`0x8009FC40`).

Found and fixed: `text_speed` instant froze the game on both images when a button was held while text printed. It
wrote a letter delay of 0, and the text draw (`0x8001BB74`, translated `0x8001BE74`) divides by it. Both speeds
now write 1. A state saved with the old instant can still hold the 0 until the next text box is set up by the game.

Found and fixed: that left `text_speed` with no effect on windows that were already set up, in a loaded state or
after changing the option while playing. As on EP, each open window now gets the game's own flag every frame (window
+0x18: `0x20` accelerated, `0x40` whole page, tested at `0x8001BC98` / `0x8001BF98`; window table `0x80078610` /
`0x8007B6E0`). On Rev 1, from a state in the opening scene, a page took 66 frames at normal and with the old
instant; 2 with the new one.

| Check (f192 000-344 864) | Result |
|---|---|
| Errors in the log | none: no exception, no unimplemented call, no engine stop |
| Sound | `--dump-audio` over all 2 548 seconds: median RMS 1 856; 6 seconds are silent, all at scene changes (f204 780-204 900 after the battle, f292 920, f326 340, f328 140) |
| Native code vs interpreter | the recorded inputs and pokes replayed by `--boot`: RAM identical at f247 499, f293 034 (interpreter against the native play) and f344 864 (both replays), 152/152 frames identical; 68-71 frames/s interpreted, 167 native. F92 carries the encounter patch, so it ran interpreted in both |
| Pictures | looked at: the summon screens and the summon effect in the Velvet Room. The dungeon, battles and scenes were judged by RAM, text and picture numbers only |

## What is missing / unknown

- The story was played through the Seven Sisters High dungeon to the open city map (translated image, f344 864);
  nothing after that (the next step is the Peace Diner in Yumezaki). In that dungeon, random battles were off and the
  boss was beaten with raised stats. Rev 1 is played only to the school's 2F (above).
- A card saved on the translated image does not load on Rev 1 (see "Cards across images"); default cards
  are kept per image for that, explicit card paths are not.
- Only Rev 1 is compared against a reference emulator (PCSX-Redux, up to the 7th overlay load); the translated
  image is only checked against the interpreter.

## Credits

- [Persona2Recomp](https://github.com/jermspeaks/Persona2Recomp) (GPL-3.0), a static recompilation of
  this game: its `DISC.md` / `disc_probe.json` were the reference for the disc identity (serial, boot EXE,
  load address, entry point), all re-checked on the disc. Nothing from its `generated/` folder was used. Its
  symbol map is still empty, so the engine addresses above were found by matching against EP's code.
- [OpenBIOS](https://github.com/pcsx-redux/nugget/tree/main/openbios/patches) (PCSX-Redux, MIT): its
  `patch_pad_*.c` notes explain the libapi `_patch_pad` kernel patch.
