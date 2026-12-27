# Achievements

Steam-style achievements for the four games. The games detect and write the unlocks and show a pop-up in their
window; the launcher lists them. The code is `src/achievements/` (definitions, store, detectors, pop-up), used by
`personarm_sdl` (Persona 2) and `personarm_ctr` (the 3DS games). All titles and descriptions are our own words.

## Contract (games and launcher)

**Definitions**, shipped in the repo and in the release next to the programs: `data/achievements/<game>.json`, with
`<game>` one of `p2ep`, `p2is`, `smt4`, `smt4a`:

```json
{"game": "p2ep", "achievements": [
  {"id": "first_battle", "title": "Into the Fray", "description": "Face your first battle.", "hidden": false, "icon": "battle"}
]}
```

`id` is snake_case and unique in its file; `title` and `description` are plain ASCII (the in-window font); `hidden`
(default false) and `icon` (an optional name, for the launcher) may be left out. The programs look for
`data/achievements/<game>.json` in their own folder or above it, then in the current folder or above it (a release
has it next to the executables, a developer build finds the repo's).

**Unlocks**, written by the game: `achievements-<game>.json` in that game's save folder:

```json
{"game": "p2ep", "unlocked": {"first_battle": 1798373846}, "progress": {"play_seconds": 355}}
```

`unlocked` maps an id to the unix time (seconds) it was first unlocked. `progress.play_seconds` is the game's own play
time counter (seconds the game ran, not paused or in the in-game menu) behind the play-time achievements; readers may
ignore it. The game writes the file atomically (a temporary file, then a rename), after reading it again and merging:
every id on disk is kept, with the earlier time. A file that does not parse is kept as `achievements-<game>.json.bad`
before a new one is written. The file is written at each unlock, once a minute of play and when the game closes.

| Game | Save folder | File |
|---|---|---|
| Persona 2: Eternal Punishment (JP `SLPS-02785`, US `SLUS-01158`) | `general.save_dir` of settings.json when set, else the settings folder: `%APPDATA%\PersonaRM\PersonaRM\` (Linux `~/.local/share/PersonaRM/PersonaRM/`), the folder of its memory cards and save states | `achievements-p2ep.json` |
| Persona 2: Innocent Sin (`SLPS-02100`, both images) | the same folder | `achievements-p2is.json` |
| Shin Megami Tensei IV (USA, `00040000000E5C00`) | `<data>/user`, the folder of its saves: `%APPDATA%\PersonaRM\ctr\00040000000E5C00\data\user\` from the launcher (`--save-dir` wins when given) | `achievements-smt4.json` |
| Shin Megami Tensei IV: Apocalypse (USA `000400000019A200`, Europe `00040000001A6B00`) | `<data>/user` of its title id, as SMT IV | `achievements-smt4a.json` |

## Setting

`"on"` (default), `"quiet"` (unlocked and written, no pop-up) or `"off"` (nothing tracked or written):

- Persona 2: `general.achievements` in settings.json (docs/SETTINGS.md); the launcher's Settings page
  ("Achievements": On / No pop-up / Off) and the in-game menu (Settings > Interface > Achievements).
- 3DS: top-level `achievements = "on"` in `<data>/../zakuro/settings.toml`, the file the launcher writes; the launcher's
  3DS game page (ACHIEVEMENTS, one setting for both 3DS games) and the pause menu (Settings > Achievements). The launcher
  reads the pause menu's change back after the run, as it does the screens and controls.

A change in either in-game menu applies at once: off stops tracking, on or quiet starts it (when the session may track,
below) and only "on" shows the pop-up.

Only a player's session unlocks anything: `personarm_sdl --hidden` and `personarm_ctr` without `--window` (or with
`--hidden`), as tests and tools run them, track nothing unless the environment sets `PRM_ACHIEVEMENTS` (any value;
`PRM_ACHIEVEMENTS=trace` also prints what the detectors read, on change).

## The pop-up

Bottom-right of the window: a dark card with the in-game menu's red accent, a trophy, "ACHIEVEMENT UNLOCKED" and
the title; it slides in, stays about 5 seconds and slides out; several unlocks queue. It is drawn with the in-game
menu's commands (`ui::Render`) after `--screenshot`, `--dump-dir` and `--dump-frame` read the picture, so it is
never in a dump, and it plays no sound. The log gets `[achievements] unlocked <id>: <title>` and the frame.

## Achievements and how they are detected

Persona 2 (`p2ep` and `p2is`, the same set): the scene mode word (`SceneModeAddress` in
`src/engine/gameplay_patches.cpp`; docs/BATTLE_TOUR.md, docs/INNOCENT_SIN.md) and memory card 1.

| id | Title | Detected when |
|---|---|---|
| `journey_begins` | The Story Begins | the scene mode is 1 (the town field: the story's first scene runs there) |
| `first_battle` | Into the Fray | the scene mode is a battle (`& 0xFF == 2`, 0x1002) |
| `first_save` | Memories Kept | the game writes a save block (blocks 1-15) of the card in slot 1; the frame of block 0 it writes at boot does not count |
| `play_1h` / `play_10h` | Settling In / Devoted | `play_seconds` reaches 3,600 / 36,000 (emulated frames / 60) |

Shin Megami Tensei IV (`smt4`, USA only: the addresses are that image's): the save block the game keeps in memory
(the same addresses as the Macca and EXP enhancements, `games/smt4/overrides/multipliers.c`). Only changes between
two frames with the save loaded count.

| id | Title | Detected when |
|---|---|---|
| `first_victory` | Baptism of Fire | the hero's EXP (`0x08291CC0`) grows from one non-zero value to a higher one: a battle won. Loading a save moves it from 0, which never counts, so a new game's very first battle is not seen, the next one is |
| `first_spend` | Money Talks | Macca (`0x08291C8C`) drops from one non-zero value to a lower one: paid at a shop or to a demon |
| `play_1h` / `play_10h` | Settling In / Devoted | as above (console frames, 59.83 a second) |

## Checked

Headless, muted, on copies in a scratch folder (`PRM_ACHIEVEMENTS=trace`):

| Game | Run | Unlocked at |
|---|---|---|
| EP (JP disc 1) | `docs/examples/disc1_save_to_card1.txt` from power-on, new card | `journey_begins` f6 074 (the shrine scene), `first_save` f20 833 (the save chosen ~f20 800); nothing at f1 655, where the game writes block 0 of the new card |
| EP (JP disc 1) | a state in battle: the map tour's office state with `personarm --warp-battle 1`, loaded as slot 0 | `first_battle` on its first frame (scene mode 0x1002); the pop-up in the hidden window's picture (`PRM_WINDOW_SHOT`) |
| IS (translated image) | `docs/examples/is_tr_save_courtyard_to_card1.txt` from power-on | `journey_begins` f2 262, `first_save` f35 181 ("Saving complete." ~f35 200) |
| IS (translated image) | the same warp from a field state | `first_battle` on its first frame |
| EP, SMT IV | a store holding 3,590 / 35,990 play seconds, then 10-15 s of play | `play_1h` / `play_10h`; the other unlocks in the file kept |
| SMT IV (USA) | the story tour's `battle1` (the owner's save) | `first_victory` f4 021 (EXP 31 to 38); nothing while the save loads (EXP 0 to 31, three times) |
| SMT IV (USA) | `battle2` (from battle1's save) | `first_spend` f4 153 (450 to 442 Macca, to the Centaur), `first_victory` f5 481; nothing during the game's save at the end |

The pop-up's look is checked offscreen by `unit_test_ingame_menu_render` (`PRM_MENU_SHOTS=<dir>` writes it as a PNG).
A Macca threshold was tried and left out: no scripted play reaches one.

## Adding one

Add it to the game's JSON, then its condition to the game's detector in `src/achievements/achievements.cpp` (the hosts
read the values once a frame), and check it triggers with a script or save state before shipping. Ids are never
renamed or removed: players' files keep them.
