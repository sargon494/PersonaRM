# Map tour: every field area without playing

Widescreen, interpolation, high resolution and the GPU renderer have to look right in every area of the
game, and nobody can play the whole game to check. The map tour loads one save state in a field,
triggers the game's own map change to each area in turn (as a door does), captures a 4:3 and a 16:9
frame, flags suspicious ones and writes a contact sheet a human can scan in minutes.

No game data is in this document or in the repository: only addresses and how to run the tour.
Screenshots, states and cards stay in a folder outside the repo.

## How the game changes map (JP disc 1, SLPS-02785)

| What | Address | Confidence | Evidence |
|---|---|---|---|
| Field area id (field bank) | `0x8007E33E` (s16, `0x8007D1E8+0x1156`) | HIGH | the map-change code `0x8002A5D8` reads it and loads `FILEPOS[0x39 + area]` (table `0x80083948`, so area 0 = F0057) with `0x80027438(lba, 0, sectors, 85, cb)`; watched: `--warp-map 11` reads LBA `0xAA31` = F0068. Writing it and requesting a change loads that area (every capture of the tour) |
| Entry / room word | `0x8007E340` (s16) | MEDIUM | set by an event-script opcode of F0042 (`0x800C1B2C`: `lhu v0,0(args); sh v0,E340`); the scene table at `0x80072C70` and the F0042 table at `0x800D9288` (299 rows) are indexed by it; it changes on every real room change (`0x68 → 0x96 → 0x97 → 0x98` in the opening). With only the area changed the area's script picks its own start; what the word selects exactly (door, room, story step) is not traced |
| Previous room | `0x8008227A` (s16) | MEDIUM | holds the last value of `0x8007E340` after each change |
| Field request byte | `0x800DE798` (u8, F0042 data) | HIGH | F0042's per-frame handler `0x800BEBF8` switches on it (jump table `0x800AB10C`, 16 cases); 1..5 store the scene request `{0x2D, 0x800932A0}` (F0045, or `0x80093558` when byte `+5` is set) in `0x8007E2AC/0x8007E2B0` |
| Scene request (id, entry) | `0x8007E2AC` / `0x8007E2B0` | CONFIRMED | OVERLAY_MAP OV-003; the scene loop loads the id in slot A and calls the entry |
| Map-change overlay | F0045 at `0x80093000`, entry `0x800932A0` | HIGH | fades out, calls `0x8002A5D8` (load the area bank), returns; the scene loop then reloads F0042 (scene mode 1) |

A real door, as seen in the harness log of the opening (`docs/examples/disc1_new_game_to_field.txt`):
`scene request id 0xFFFFFFFF -> 0x2D entry=0x800932A0`, `load_file_by_id(F45)`, request back to -1,
then `load_file_by_id(F42)`, with `0x8007E340` and `0x8007E33E` already holding the new values when
F0045 runs (RAM diffs with `--dump-ram-at-loads`).

Two field overlays exist: F0042 (scene mode 1: towns, buildings, story rooms) and F0736 (scene mode 0,
loaded when continuing a save made in a dungeon such as the school 3F). The warp drives F0042 only; an
area that the real game shows with F0736 still loads, under F0042, with its event script.

## US disc (SLUS-01158)

| What | JP | US | Confidence | Evidence |
|---|---|---|---|---|
| Field area id | `0x8007E33E` | `0x8007FA5E` | HIGH | the US map-change code `0x8002A88C` is the JP one instruction for instruction with base `0x8007E908` (JP `0x8007D1E8`), `lh v1,0x1156(s0)`; in the US office state it holds 3 like the JP one; `--warp-map 11` loads F0045 then F0042 and shows the area-11 scene in English |
| Entry / room word | `0x8007E340` | `0x8007FA60` | MEDIUM | same base `+0x1158`; holds `0x98` in the US office state, as in JP |
| Field request byte | `0x800DE798` | `0x800E2F90` | HIGH | F0042's per-frame handler found by its prologue at `0x800C2C18` (JP `0x800BEBF8` + `0x4020`): `lbu v1,0x2F90(s1)` with `s1 = 0x800E0000`, `sltiu 16`, jump table `0x800AF10C`; the overlay data moved by `+0x47F8`, not the `+0x4000` of the code |

The resident words moved by `+0x1720`, like the scene mode word (`0x8007E298` / `0x8007F9B8`). The US
state for the tour: `docs/examples/us_new_game_to_field.txt` cut before f17550 (free movement in the
Kismet office), `--max-frames 17550 --save-state-at 17550 <out>/us_office.state`.

## Harness options

```
personarm --boot <disc1.cue> --load-state <field.state> --warp-map <area>[:<entry>] [--warp-at <N>] ...   (EP JP or US, or IS)
personarm --boot <disc.cue> ... --poke-at <N> <hex addr>=<hex value>[:<bytes 1|2|4>]   (repeatable)
```

- `--warp-map` writes the area word (and the entry word when given), then the request byte, at the
  first frame from `--warp-at` (default: the first frame run) in which the scene mode is 1 (F0042 field).
  The log shows `warp area N entry ...`, then F0045 and F0042 loads. Area and entry take decimal or `0x`.
- `--poke-at` is the generic form (`--poke-at 18860 8007E33E=B:2 --poke-at 18860 800DE798=1:1` is the
  same warp by hand).

## Tour

1. A state in the F0042 field (copy cards, never use the originals):

   ```
   personarm --boot <disc1.cue> --input-script <copy of disc1_new_game_to_field.txt cut before f18800> \
       --max-frames 18850 --save-state-at 18850 <out>/office.state
   ```

   US: `us_new_game_to_field.txt` cut before f17550, `--max-frames 17550 --save-state-at 17550`.

2. The tour (Python 3 + Pillow; developer tool, not shipped):

   ```
   python tools/map_tour/map_tour.py --exe build/Release/Release/personarm.exe --disc <disc1.cue> \
       --state <out>/office.state --out <out>/tour_jp --areas 0-323 --jobs 12
   ```

   Per area it runs the harness twice (4:3 and `--widescreen 16:9`) for 600 frames after the state,
   keeps the last non-black frame of each, and writes `<out>/tour_jp/index.html` (one row per area:
   4:3 | 16:9 | flags) and `summary.md`. Several `--areas` runs into one folder share the sheet.
   `python tools/map_tour/map_tour.py --self-test` checks the edge detector.

Flags (16:9 frames are anamorphic, 320 wide; the 4:3 picture covers x = 40..280):

| Flag | Meaning |
|---|---|
| HIGH edge step x=40/280 | a sharp vertical luminance step at the old 4:3 edges on most rows: a 2D layer (fade, tint, shadow) drawn 4:3 only over a widened 3D scene, the "square of shadows" |
| HIGH hang / crash / engine stopped / BIOS unimplemented / field not reloaded | the harness did not get through the change |
| MED dark side bands | side bands much darker than the centre and the lit picture cut at the old 4:3 edge (a room narrower than the view leaves the same void in 4:3: not flagged) |
| MED 2D bottom mismatch | the message-window area differs between 4:3 and 16:9 (squeezed): 2D pieces may have moved apart; coarse, 3D motion also raises it |
| LOW black in side band | the side bands show no geometry where the 4:3 frame does: usually a small room with nothing beyond the 4:3 camera |
| LOW mostly black 4:3 | empty bank, fade or dark room |

## Player-config pass (`--sdl`)

The headless harness has no GPU renderer and no interpolation. With `--sdl <personarm_sdl.exe>` the tour
also saves a state at the end of the 4:3 harness run of each area (`--save-state-at`, after the 600
frames) and runs `personarm_sdl` twice from it (`--hidden --unthrottled --mute --no-recomp --load-state 0`,
a per-area settings file whose `general.save_dir` holds the state as `<serial>.state0`):

- `--renderer gpu --resolution-scale 4 --interp 120`, 4:3: every present of the next 90 frames (still for
  60 frames, then right held 30 frames: the player walks where the area allows it);
- `--renderer software --resolution-scale 4 --interp 60`: the reference, at the same internal scale and
  without interpolation (`SCALE` in `map_tour.py`). Emulation does not depend on the renderer, so software
  frame f is what the game drew at f, and a non-interpolated GPU present of it must be byte-identical.
  (The 1x tour of the headless harness is unchanged.)

```
python tools/map_tour/map_tour.py --exe build/Release/Release/personarm.exe --disc <disc1.cue> \
    --state <out>/office.state --out <out>/tour_jp_gpu --areas 0-323 --jobs 12 \
    --sdl build/Release/Release/personarm_sdl.exe
```

The presents (about 850 MB per area) are deleted after the analysis (`--keep-presents` keeps them); each
area keeps `gpu/shot.png` (a still present) and the worst crop of each check (`gpu/crop_*.png`), the
metrics are stored in `result.json`, and `--reflag` re-applies changed thresholds to them. The first 8
frames after the load are not judged (the GPU upscaled VRAM and the interpolation history refill).
The software frames f-4..f+3 are the *window* of GPU present f: interpolation shows the game one or two
frames late, and the GPU picture of the double-buffered game can be up to two frames ahead of the software
display. A pixel is *still* when the window's software frames agree there (grown by one 1x pixel).
All comparisons are at 4x; thresholds and counts stay in 1x units.

| Flag | Check | Threshold (`map_tour.py`) |
|---|---|---|
| HIGH GPU present went back in time | a present matches only software frames older than one an earlier present already showed (more than 0.5 mean luma closer to them): the picture steps back, a visible flicker | any |
| HIGH / MED GPU jitter in a still scene | consecutive GPU presents, block-averaged to 1x, change by more than 8 on still pixels, only while the window's software frames change by at most 5 mean luma (`MOVING_LEVEL`: in fast motion an interpolated in-between position covers pixels no game frame covers) | MED > 20 px, HIGH > 300 px (1x pixels) |
| MED GPU frame differs from software at the same scale | a non-interpolated present equals none of the window's software frames exactly | > 1 present |
| MED GPU thin stray lines | hi-res pixels more than 48 from the software 4x frame, on still pixels away from software edges (grown by one 1x pixel), that a 3x3 opening removes (1-2 px wide: seams, outlines) | > 400 hi-res px in one present |
| MED GPU differs from software | median over presents of the mean difference between the GPU present and the best software frame of the window | > 16 |
| MED GPU spike | one present's difference above the median of the 16 presents of its kind (exact or interpolated) around it (a pop or flash) | > 8 |
| HIGH GPU pass: ... | the SDL run hung, crashed, could not load the state or fell back to software | |

Crops in the sheet: back in time = earlier present, this present, change x4; jitter = present, next
present, change x4; lines = GPU, software 4x; spike = previous present, this present, software;
differs = GPU, software (both box-downscaled to 1x for the sheet). The GPU pass runs at 4:3 only (comparison with the 4:3 software frame).

## Area range and full-run results (JP SLPS-02785 and US SLUS-01158, both disc 1)

Field area `n` loads `FILEPOS[0x39 + n]` (8-byte rows: LBA, size in bytes). Banks with real content run
from area 0 to **323** (F0057..F0380); areas 324..336 are 13 empty `0x800` placeholders, 337..340 load
non-field data, and from 341 the field is not reloaded (`HIGH field not reloaded`). Inside 0..323 these are
empty placeholder banks (mostly black frame, not defects): 23 27 47 49 50 51 78 105 106 109 111 162 168 169
206-208 211-228 261 262 307 308 316 317 (JP also 66 125 145 151, which are only mid-event at frame 600: the
US run is in a flash or a lit scene there). So `--areas 0-323` is the full tour (default now).

Full tour (4:3 + 16:9 + `--sdl`, 324 areas per disc, `office_wt` / `us_office` states, release build of
`main` at v0.2.7): no HIGH flag in 4:3 or 16:9 (no edge step at x=40/280, no hang, no unimplemented BIOS
call), JP and US give the same flags. 19 areas per disc keep a flag after triage, all in the GPU 4x / 120 Hz
pass: 3, 5, 204, 235, 236, 247, 248, 257, 258, 273, 274, 283, 284, 293, 294, 296, 311, 321, 323.
Systematic checker false positives fixed here: `MED dark side bands` (a room narrower than the view, 7 areas)
and `jitter in a still scene` during fast motion (about 28 areas, `MOVING_LEVEL`). One GPU-pass crash in 648
runs (JP area 85, exit 1 without a message) did not reproduce.

## Innocent Sin (SLPS-02100)

The same engine: the map-change overlay is F0164, the field F0161, and the addresses are in
[INNOCENT_SIN.md](INNOCENT_SIN.md#engine-addresses-boot-harness-tours) (keyed by image: Rev 1 and the
fan-translated `.chd` have different boot EXEs). Area `n` loads `FILEPOS[181 + n]`. Banks with field content
run from area 0 to **396** (sizes in whole sectors); from 397 on the rows are other data (sizes not a multiple
of `0x800`) and the field is not reloaded. `map_tour.py` knows the serial: `--areas` defaults to 0-396 and the
reload check looks for F0161.

The state: the first free movement behind the school,

```
personarm --boot <IS Rev 1 .cue> --input-script docs/examples/is_rev1_new_game_to_field.txt \
    --max-frames 12350 --save-state-at 12350 <out>/r1_field.state
personarm --boot <IS translated .chd> --input-script docs/examples/is_new_game_to_field.txt \
    --max-frames 13950 --save-state-at 13950 <out>/tr_field.state
python tools/map_tour/map_tour.py --exe build/Release/Release/personarm.exe --disc <IS .cue/.chd> \
    --state <out>/r1_field.state --out <out>/map_r1 --jobs 12 --sdl build/Release/Release/personarm_sdl.exe
```

Most areas start their own event scene (the warp keeps the opening's story flags), so the frames are often
mid-dialogue; that is still the area's 3D scene and 2D layer.

Full run (2026-11-29, 397 areas per image, 4:3 + 16:9 + `--sdl`, release build of this branch): no hang,
crash, unimplemented BIOS call or field-not-reloaded; Rev 1 and the translated image give the same flags.
11 areas end on a black or mostly black frame (fade or empty bank: 20 21 96-99 130 163 225 246 362).
31 areas flagged HIGH/MED per image; after triage:

| Area | Mode | What it looks like | Verdict |
|---|---|---|---|
| 206 | GPU 4x, interp 120 | `HIGH back in time`: in the Aquarius room (scrolling tiled floor, rotating emblem) the interpolated presents between f12976 and f12978 are equally far from both (18.6 / 18.5 mean luma) but nearer f12980 (14.6), because f12980 looks more like f12976 than f12978 does (the animation nearly repeats every 4 frames); the next exact present (f12978) then counts as a step back. The software interpolator at 1x gives the same distances to 0.01, and the GPU 1x presents equal them | artefact |
| 35 | GPU 4x | stage-light beams are gouraud semi-transparent GP0 lines (`52h`, e.g. (243,71)-(245,30)): software 4x draws the DDA's steps as 4x4 blocks, the GPU a straight one-pixel parallelogram, so beside each step the two are up to half a 1x pixel apart (the "one pixel off" and the gaps over the face); 1008 differing hi-res px in f12955, all within 1.5 1x px of a logged line. 15 of them are a zero-length line (one point), coloured as a gradient across its block on the GPU, flat (first colour) in software | line design (GPU_RENDERER.md, lines) |
| 144, 151, 153, 158, 165, 167 | GPU 4x | the speed lines are 256 gouraud semi lines, black to white: the GPU interpolates the colour along the fine parallelogram, software per 1x step; 132 differing hi-res px in f12972 (area 144), none away from a line | line design |
| 374 | 16:9 | `HIGH edge step x=280`: half the frame is black, so the typical column step is ~1 and a tree edge at x=280 counts as a step; no seam in the picture | artefact |
| 183 206 222 260 292 293 315 316 334-337 353 354 367-370 377 | GPU 4x, interp 120 | `MED spike` at f+60/61, when the held right starts the walk and the camera starts to pan: the exact present is one game frame behind the software frame of the same number (allowed by the window); pairs of areas are the same scene | artefact |
| 85, 319, 321, 381 | GPU 4x, interp 120 | `MED jitter` 33-120 px: scenes that keep moving slowly at 30 fps (camera drift, an idle animation) under `MOVING_LEVEL`; the interpolated present lies between its two game frames | artefact |

Crops: `<out>/map_r1/<area>/gpu/crop_*.png` (`crop_back.png` for 206, `crop_gross.png` for the "differs" ones).

Re-run (2026-11-30, release build of `main` after the IS 16:9 fix of the shared 2D classifier, both images, same
states and options): the same 31 flagged areas with the same flags on each image, and every 4:3 and 16:9 frame
(2 x 397 per image) byte-identical to the 2026-11-29 run: the classifier change touches no field area at this
story point (the dungeon compass is F92, not reached by `--warp-map`). The table above stands. The later fix
for IS battle characters during summons (docs/BATTLE_TOUR.md) leaves every Rev 1 map frame byte-identical too.

### Later game at 16:9: areas, dungeons, movies (2026-12-08)

Player settings (16:9; software 1x, GPU 4x and GPU 4x PGXP, each at 120 Hz against its 60 Hz run), translated image:

- **397 areas:** no crash, hang, exception or 4:3 fallback. The flags are the artefacts above; "GPU differs" is at
  most 685 of 76 800 px. In the two areas traced it is fine pixel columns of squeezed text, and it is gone at 4:3 in
  the 12 areas compared. One-frame pops are the game's own animation (the same at 4:3 in those areas); area 25 had a real one at 16:9, gone with
  the battle fixes.
  Rev 1, 20 areas: nothing new.
- **Dungeons (F92):** entered as event `0x800BCA7C` does: game state `[0]` dungeon, `[1]` floor, `[3]` x, `[4]` y, `[9]`
  direction, scene mode 0, field request byte 1. Dungeon d is file 97 + d: 40 dungeons, 143 floors. Every floor loads and
  takes walk and turn input with no exception; the player pass ran on one floor of each. Dungeon 39 has no
  encounters; dungeon 3 is nearly black at 4:3 too (a light circle). Fixed: its darkness broke up for a frame while
  turning at 16:9 (a layer quad with a repeated corner on one stale GTE point counted as 3D).
- **Movies:** all 20 ids (request byte 9, id at game state `+0x10B4`) decode, have sound, end and return to the field;
  each also ran to its end in `personarm_sdl` with `--fmv-quality enhanced`, GPU 4x (98-100% of the tiles enhanced).

EP JP, 17 areas against the build before: 4:3 identical; at 16:9 only area 97 changes (its dialogue box, portraits
and text were stretched as background, now 4:3 like everywhere else).
