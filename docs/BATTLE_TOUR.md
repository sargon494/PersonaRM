# Battle and menu tour: battles and menus without playing

The map tour (docs/MAP_TOUR.md) visits every field area. The battle tour does the same for battles and
the main menu: from one save state in the F0042 field it starts each event battle the way a field event
does, plays a fixed sequence of turns, opens each main-menu screen with scripted input, and checks every
case automatically. No game data is in this document or in the repository: only addresses and how to run
the tour. Screenshots, states and logs stay in a folder outside the repo.

## How the game starts a battle (JP disc 1, SLPS-02785)

Game state block at `0x8007D1E8` (US `0x8007E908`, +0x1720 like the other resident words).

| What | JP | US | Confidence | Evidence |
|---|---|---|---|---|
| Event battle id (u8, state +0x1109) | `0x8007E2F1` | `0x8007FA11` | HIGH | stored by the F0042 event function `0x800BE754` (US `0x800C2774`): `sb a0,0x1109`, with the two writes below. The battle overlay (F0789 at `0x800AB000`) reads it: `0x800ADB48` takes the event battle table when it is non-zero and the random formation otherwise; `0x800AD320` checks `id - 1 < 63`. `--warp-battle N` reaches the battle for every N in 1..63 on JP and US; ids 64..255 load the overlay and stay on the white transition frame |
| Scene mode (u32, state +0x10B0) | `0x8007E298` | `0x8007F9B8` | CONFIRMED | 0x1002 = battle (scene table entry 2, F0789); the same event function writes it, and so does the F0736 dungeon field on a random encounter (`0x800ABAEC`) |
| Field request byte | `0x800DE798` | `0x800E2F90` | HIGH | value 6 = case 6 of the F0042 per-frame switch (`0x800BECA0`): scene request `0x2E` (F0046, the battle transition) with entry `0x80093004` (US `0x80097004`); the event function stores 6 |
| Battle end | scene request `0x31A` (F0794, results) entry `0x8009328C` | | HIGH | seen in the harness log after every won, lost or fled battle; the scene mode goes back to the field's |

Random encounters (dungeons, F0736) take another path, documented here for later work:

| What | JP | Confidence | Evidence |
|---|---|---|---|
| Formation (u8, +0x1108) | `0x8007E2F0` | MED | row of the formation table `0x8006EFC0` (12 bytes: 5 halfwords, bits 14-15 = enemy slot 1..3, then a word); read by the battle overlay `0x800BAF54` |
| Enemy kinds (5 x u8, +0x110A) | `0x8007E2F2` | MED | copied from the group table `0x8006ECC0` (3 bytes per group) by `0x80017CFC` |
| Encounter roll | `0x80017A04` | HIGH | (docs/SETTINGS.md, encounter_rate) zone `+0x1100` -> encounter set (`0x80017B38`, zone rows at `0x8006F9BC`) -> group and formation (`0x80017CFC`, sets at `0x8006FDBC`: 8 rows of chance, group, 6 formations). In the school 3F the first two battles are group 1 and group 3, formation 6 |
| Forced encounter (F0736 data, u8) | `0x800CABB8` = 2 | MED | the F0736 encounter step skips the roll and starts the battle with what `+0x1108..+0x110E` hold (`0x800ABAB4`) |

A random group can be fought by hand from a dungeon state (`--poke-at` formation, kinds, then `0x800CABB8=2:1`),
but only groups of that dungeon: the dungeon loads its own demons, and a group from elsewhere ends in address
errors (group 100 in the school: `unhandled CPU exception code 4`). For that reason the tour uses event
battles, which bring their own demons and arena from any F0042 field. Group ids found in the tables: 1..214
with gaps; the US random-encounter addresses are not located.

## Harness option

```
personarm --boot <disc1.cue> --load-state <F0042 field.state> --warp-battle <1..63> [--warp-at <N>] ...   (EP JP or US; IS 1..60)
```

At the first frame from `--warp-at` with the scene mode 1 (F0042 field) it writes the battle id, scene mode
0x1002 and request byte 6, the three writes of the event function. The log shows `warp battle N`, F0046, the
battle overlay read into `0x800AB000` (US `0x800AF000`), and at the end F0794 and the field again.

## Tour

The JP state of the map tour works (`office_wt.state`: the Kismet office after the opening, docs/MAP_TOUR.md).
Build the native code for this build first (`personarm_native <disc1.cue>`): the tour runs every case twice.

```
python tools/battle_tour/battle_tour.py --exe build/Release/Release/personarm.exe --disc <disc1.cue> \
    --state <out>/office_wt.state --out <out>/battle_tour --battles 1-63 --menus all --jobs 8 \
    --sdl build/Release/Release/personarm_sdl.exe
```

Each case runs the headless harness from the state, interpreted and with `--recomp`, frames every 30:

- battle N: `--warp-battle N`, 1800 frames; circle every 60 frames from +300 (行動: one turn of each
  member's default action; it also advances dialogue and the results), then down x4 and circle (逃走) at +1640;
- menu: square (main menu), the cursor to the entry, circle, circle again on its first item, then cross x4,
  1300 frames. Entries: magic, items, status (個人データ), cards (カードリスト), analyze, config, load, save.
  No memory card is inserted, so load and save stop at the "no card" message.

`<out>/index.html` has one row per case (three interpreter frames, the GPU shot and crops, flags) and
`summary.md` the flags. `python tools/battle_tour/battle_tour.py --self-test` checks the checker.

| Flag | Meaning |
|---|---|
| HIGH no warp / battle not reached | no `warp battle` line, or no battle overlay load after it |
| HIGH menu did not open | the frame 500 after the state looks like the first one (mean luma difference < 10) |
| HIGH emulator exception | `unhandled CPU exception` in the log (count and the first EPC) |
| HIGH hang / crash / engine stopped / BIOS unimplemented | the harness did not run to the end |
| HIGH black / stuck frame | every frame black after +100, or no frame changed from +300 to the end with input pressed |
| HIGH native RAM / frames differ | `--recomp` run against the interpreter: RAM hash at the end and every dumped frame |
| GPU flags | as in the map tour (docs/MAP_TOUR.md, player-config pass): `personarm_sdl` from a state at +450 (battle: the command menu, circle at +30 starts a turn) or +560 (menu: down then up), GPU 4x 120 Hz against software 4x, 90 frames |

The 2 MB RAM images and the native run's frames are deleted once compared; the GPU presents too (`--keep-presents`).
`--widescreen 16:9` runs the interpreter and native cases at 16:9 (the GPU pass stays 4:3, as in the map tour).

Limits: the office state has Maya alone and an early story point. Magic, status, cards and analyze answer
"現在は選択できません" there, so those four cases only check the main menu itself; a later state covers them.
Battles are fought with that party whatever the story expects. Run the tour alone on the machine: two heavy
runs at once once made eight cases exit with code 1 and truncated logs, and they passed when run again.

## Results (2026-11-28, office state, 63 event battles + 8 menu cases per disc)

| Cases | Disc | Mode | What it looks like |
|---|---|---|---|
| b002, b005, b006, b008-b011, b014, b015, b021, b036-b039 (HIGH), b034, b035 (MED) | JP | GPU 4x, interp 120 | one interpolated present (about 80 frames after the GPU pass start, when the battle camera starts to move after the turn starts) shows the arena floor at another angle and lighting (grid lines, lost vignette), then the next exact present is right again: a one-present floor pop on each camera move |
| b040-b044, b046-b052, b054 | JP and US | interpreter and native alike | address-error exceptions (`code 4` at `0x800132B4` / `0x80013044` JP, `0x80013138` / `0x80012EC8` US) from the battle intro on; the party is not drawn and the battle does not go on. Probably the event expects party members the office state does not have; to be checked on a reference emulator or from a later state |
| b063 | JP and US | both | address errors from the intro (`0x80012494` JP); the last id the overlay accepts, probably unused |
| b045, b062 | US only | both | `code 5` (store address error) at EPC `0x3F800048` / `0x1F800048`: a jump outside RAM. Both pass on JP. Test-state artefact, the same cause as b040-b054 (below) |

b045 / b062 on US, traced (2026-11-29): from about f18300 the resident walker that faults in b040-b054 (called
from `0x80012CB8`, the code 4 sites `0x80013138` / `0x80012EC8`) runs with a pointer just past the end of the
2 MB RAM (`t1` = `0x802008D5` in b062, `0x8020E1DD` in b045) and stores halfwords through it (`sh` at
`0x80013614`, `0x80013638`, `0x80013648`, value `0x00F2`). `0x80200000+` is a RAM mirror on the console too (the BIOS sets an
8 MB mirrored window; the game's own stack lives at `0x807FFxxx`), so the stores land in the kernel area:
b062 overwrites `B(17h)` ReturnFromException in the B0 table (`0x8D0` -> `0x00F20000`; the game's next
ReturnFromException jumps there), b045 the priority-0 interrupt chain head (`0x8000E1C0`; the next interrupt
calls `0x20202020`). The emulator does what the hardware would with these stores; the walker reads data the
missing party members would have set up, and which ids fault, and how, depends on stale RAM (JP: address
errors in the other ids, none in 45 and 62). No PCSX-Redux comparison: the reference gate (G1) only runs
from power-on, not from a save state.

Native code matches the interpreter (RAM at the end and every dumped frame) in every case on both discs.
No menu case is flagged.

## Innocent Sin (SLPS-02100)

The same three writes start an event battle: the F0161 event function `0x800BCBAC` (Rev 1; translated
`0x800BCDF8`) stores request byte 6, scene mode 0x1002 and the battle id at game state `+0x10F1`
(addresses per image in [INNOCENT_SIN.md](INNOCENT_SIN.md#engine-addresses-boot-harness-tours)). The field asks
for F0165 (the battle transition) and the battle overlay is read to `0x800AB000`, the slot the tour checks. The
battle overlay looks the id up in a byte table at `0x8010C56C` (Rev 1); its entries are non-zero for ids 1-60
except 18. The main menu has the EP layout (2 x 4, the same entries), so `battle_tour.py` runs unchanged.

```
personarm_native <IS Rev 1 .cue>
python tools/battle_tour/battle_tour.py --exe build/Release/Release/personarm.exe --disc <IS Rev 1 .cue> \
    --state <out>/r1_field.state --out <out>/battle_r1 --battles 1-70 --menus all --jobs 8 \
    --sdl build/Release/Release/personarm_sdl.exe
```

The state is the first free movement (docs/MAP_TOUR.md, Innocent Sin): the party is Tatsuya alone.

Results (2026-11-29, Rev 1, 70 ids + 8 menu cases): native code matches the interpreter in all 78 cases (RAM
and every frame); no GPU 4x / 120 Hz flag; every menu case is ok (save is greyed in the opening state, so
m_save only checks the menu).

| Cases | What it looks like | Verdict |
|---|---|---|
| 1-4, 7-10, 12, 14, 16, 19, 23-40, 44, 45, 48-60 (45 ids) | the battle starts, turns are played, it ends or runs | ok |
| b005, b013, b015, b021, b041, b043, b047 | address errors (`code 4` at `0x80012C74`, a model data walker in resident code) from the intro, tens of thousands; the arena, the enemies and Tatsuya are drawn and the battle goes on | the event expects party members the state does not have (as the EP b040-b054); interpreter and native alike; to check from a later state |
| b006, b011, b017, b020, b022, b042, b046 | a few address errors (`code 4` at `0x80012FE8`, or a jump to the scratchpad `0x1F8000xx`) | same |
| b018 | one `code 5` at `0x1F800140` | table entry 0: unused id |
| b061-b070 | stuck white frame, hangs (timeout) or a jump to the scratchpad | outside the table (ids 61-64 are 0, 65 on is other data): not battles |

Crops and frames: `<out>/battle_r1/bNNN/interp/`.

Translated image (same day, `tr_field.state` at f13 950, `personarm_native` run for its EXE): again native =
interpreter in all 78 cases, no GPU flag, every menu case ok. Address errors in b006, b013, b017, b020, b021,
b022, b043 only, at the Rev 1 code sites shifted by `+0x300` (`0x80012F74`, `0x800132E8`, or a jump to the
scratchpad); b005, b011, b015, b018, b041, b042, b046 and b047 pass there. Which battles fault varies with the
image because the faulting code reads data the missing party members would have set up (stale RAM differs);
it supports the party explanation rather than a fault tied to one id. Outside the table (61-70) b061, b063,
b065 stick on the white frame and b066, b068, b070 fault or hang; the others reach a frame that keeps changing.

Re-run (2026-11-30 to 12-04, release build of `main` after the IS 16:9 fix of the shared 2D classifier, same
states): at 4:3 both images give the same flags as above and every interpreter frame is byte-identical to the
2026-11-29 run; native = interpreter in every case. At 16:9 (`--widescreen 16:9`, ids 1-64 and the menus) the
flags are the 4:3 ones (the same ids fault, with other counts and sites: the 16:9 GTE changes the stale RAM the
faulting walker reads, e.g. translated b006 first faults at `0x1F800044`), native = interpreter in every case
and no menu case is flagged. Against a build before the classifier change, 7 Rev 1 battles (b001-b003, b005,
b007, b030, b033) have different 16:9 frames, all during a Persona summon: the dialogue box and the summon
effect are now squeezed (the intended change), but the characters, which IS draws before the floor
(background) and draws again after the summon's texture pass, were squeezed a second time toward the centre,
away from their shadows. Fixed (`widescreen_2d.h`: there a texture drawn as background in the last frames,
over a shadow fan and never drawn as HUD in an ordinary frame, stays background); the status panel, drawn in
the same part, stays HUD. With the fix, the 16:9 flags are unchanged on both images and native = interpreter;
the summon frames of 7 Rev 1 and 15 translated battles change (characters and enemies back at their place).

Later-game pass (2026-12-08, translated image, 16:9, a level-44 party of five written over the prison state):
battles 1-60, interpreter = native, plus software 1x / GPU 4x / GPU 4x PGXP at 120 Hz for each. **No address
error with the right party**: every id that faulted above runs; b047 needs Jun instead of Yukino. So the faults
were the missing members. 39 random battles (one per dungeon with encounters, docs/MAP_TOUR.md) also start and
play without an exception. Fixed on the way (`widescreen_2d.h`, 16:9 only unless noted):

| Seen | Cause | Battles |
|---|---|---|
| 8 frames into a Persona summon the characters jumped toward the centre | after the summon's texture pass scene sprites became HUD | all whose characters come after the floor |
| menu hand cursor 40 px left of its menu, help line stretched; prompt box stretched | an offset (E5h) or a clipped window counted as a new frame | all (EP too) |
| the cubes of the Joker arenas squeezed twice | quads split in four on the CPU were not seen as 3D; they are now also interpolated at 120 Hz (4:3 too) | 26-29, some EP arenas |
| whole picture wrong for one frame | a slow frame outlived the projections, or the Persona sprite drawn into a texture matched old ones | 2, 5, 14 |
| attack animations: characters moved to the HUD's place | a GP0 command before them; on their shadow they now stay scene sprites | EP |

Left: the translucent 48 x 32 pieces `788000CC` / `784000AC` change place for about 20 frames in b012 and b026.
At 16:9 GPU 4x text differs from software by fine pixel columns (about 700 of 76 800 px in a battle; none at 4:3).
EP JP (11 battles) and Rev 1 (5) against the build before: 4:3 frames and all RAM identical, at 16:9 the differences traced (EP battles 1, 3 and 20) are the fixes above; the rest were not traced.

EP JP at 16:9 (63 battles + 8 menus, `office_wt.state`): the same flags as a build before the change (the known
b040-b054 / b063 address errors only), native = interpreter; 9 cases (b023-b030, b036) differ, only by the
Persona summon sprite, now squeezed to 4:3 proportions instead of stretched (as IS's); the characters fix
changes 4 of them again, in one frame each. The 2D layout elsewhere is unchanged.
