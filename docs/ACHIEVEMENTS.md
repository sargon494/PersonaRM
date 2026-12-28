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

## The launcher's badge

The ACHIEVEMENTS button of the library shows a red count of the unlocks newer than the last ones its page showed
(`ach_seen` in launcher.json: the latest unlock time shown). Opening the page clears it.

## Achievements and how they are detected

Thresholds (levels, money, counts) unlock whenever the value is reached, a loaded save's included: a player who loads
a save at level 30 has reached level 25. Events (a battle won, money paid) only count as a change between two frames
of a running game, never a save being loaded. Values a game does not hold (a level over 99, money over its cap) are
taken for memory not set up yet and never count.

### Persona 2 (`p2ep`, `p2is`)

The scene mode word (`SceneModeAddress`), memory card 1, and the game state of `P2StateAddresses`
(`src/engine/gameplay_patches.cpp`):

| Disc | Money (u32 yen) | First character record | Area (s16) |
|---|---|---|---|
| EP JP `SLPS-02785` | `0x80081C88` | `0x80082E74` | `0x8007E33E` |
| EP US `SLUS-01158` | `0x800833A8` | `0x80084594` | `0x8007FA5E` |
| IS Rev 1 | `0x8007C358` | `0x8007D460` | `0x80079A94` |
| IS translated | `0x8007F428` | `0x80080530` | `0x8007CB64` |

US money is the address of published cheat codes for that disc; the others sit at the same distance from the game
state. The character records were found in our own RAM dumps: 0x54 bytes each (+4 character id, +9 level u8, +0x10 HP
/ max HP, +0x14 SP / max SP, +0x18 EXP u32); the first is the protagonist (Maya in EP, Tatsuya in IS), the later ones
are filled in for characters who have not joined yet, so only the first is read. Each disc was checked: the new-game
scripts of `docs/examples` end with 5,000 yen and the protagonist at level 1 (EP JP from the office state, EP US
`us_new_game_to_field.txt`, IS Rev 1 `is_rev1_new_game_to_field.txt`, IS translated a field state).

| id | Title | Detected when |
|---|---|---|
| `journey_begins` | The Story Begins | the scene mode is 1 (the town field: the story's first scene runs there) |
| `first_battle` | Into the Fray | the scene mode is a battle (`& 0xFF == 2`, 0x1002) |
| `first_victory` (IS) | Spoils of War | the protagonist's EXP grows after a battle scene (a save loaded changes it with no battle before). Left out of EP until a won battle is run there |
| `first_save` | Memories Kept | the game writes a save block (blocks 1-15) of the card in slot 1; the frame of block 0 it writes at boot does not count |
| `velvet_room` (IS) | A Room Between Worlds | the area is 379 (the first visit, from the Hirasaka shops) or 296 (the later visit in docs/INNOCENT_SIN.md): each Velvet Room door has its own area |
| `level_10` .. `level_99` | Finding Your Feet, Seasoned, Veteran of the Other Side, Beyond the Ordinary, Nothing Left to Learn | the protagonist's level reaches 10 / 25 / 50 / 75 / 99 |
| `yen_50k` / `yen_1m` / `yen_10m` | Rainy Day Fund / Sumaru Millionaire / Deep Pockets | money reaches 50,000 / 1,000,000 / 10,000,000 yen |
| `play_1h` / `play_10h` | Settling In / Devoted | `play_seconds` reaches 3,600 / 36,000 (emulated frames / 60) |

### Shin Megami Tensei IV (`smt4`, USA only: the addresses are that image's)

The save block the game keeps in memory at `0x08291B80`: the save file's bytes from its start (a 4 KiB piece of the
owner's save found at file offset + 0x08291B80 in a memory dump of the same moment; Macca at +0x10C and EXP at +0x140
are the enhancements' addresses, `games/smt4/overrides/multipliers.c`). The hero's level (+0x186), the stock (24 slots
of 0x604 bytes from +0x19C, the demon id at +0x46) are the offsets a published save editor for this game uses; the
demons met (+0x24C3A, a bit per demon id) we found by comparing the saves before and after the tour's `battle2`, where
the Centaur's bit is the only new one. The field object for Tokyo is docs/SMT4_MAP_TOUR.md's.

| id | Title | Detected when |
|---|---|---|
| `first_victory` | Baptism of Fire | the hero's EXP grows from one non-zero value to a higher one: a battle won. Loading a save moves it from 0, which never counts, so a new game's very first battle is not seen, the next one is |
| `first_spend` | Money Talks | Macca drops from one non-zero value to a lower one: paid at a shop or to a demon |
| `first_ally` / `stock_6` / `stock_12` / `stock_24` | Strength in Numbers / A Growing Company / Legion / Full House | 1 / 6 / 12 / 24 stock slots hold a demon |
| `met_10` / `met_50` / `met_100` | Know Your Enemy / Field Notes / Walking Bestiary | 10 / 50 / 100 bits of the demons met are set (512 bits read) |
| `level_5` .. `level_99` | Samurai in Training, Sworn Samurai, Hardened Blade, Demon Slayer, Living Legend, Peak of Humanity | the hero's level reaches 5 / 10 / 25 / 50 / 75 / 99 |
| `macca_10k` / `macca_100k` / `macca_1m` | Coin Purse / Merchant's Envy / Hoard of the Underworld | Macca reaches 10,000 / 100,000 / 1,000,000 |
| `tokyo` (hidden) | Under a Stone Sky | the field object (the word at `0x447E28`) shows map 41, Tokyo's streets |
| `play_1h` / `play_10h` | Settling In / Devoted | as above (console frames, 59.83 a second) |

### Shin Megami Tensei IV: Apocalypse (`smt4a`, USA and Europe)

| id | Title | Detected when |
|---|---|---|
| `iv_legacy` | Echoes of Another Hero | the game's own save data holds `sdds4game0.sav` with the "DDS4GAME" header and a IV hero's name at 0x80: the file the title menu's IV save import writes |
| `play_1h` / `play_10h` | Settling In / Devoted | as above |

Its save block in memory is not mapped yet, so battles, money and levels are left out for now. A new game does not
write `sdds4game0.sav` (checked to the title's Load menu, f4 500).

## Checked

Headless, muted, on copies in a scratch folder (`PRM_ACHIEVEMENTS=trace`):

| Game | Run | Unlocked at |
|---|---|---|
| EP (JP disc 1) | `docs/examples/disc1_save_to_card1.txt` from power-on, new card | `journey_begins` f6 074 (the shrine scene), `first_save` f20 833 (the save chosen ~f20 800); nothing at f1 655, where the game writes block 0 of the new card |
| EP (JP disc 1) | a state in battle: the map tour's office state with `personarm --warp-battle 1`, loaded as slot 0 | `first_battle` on its first frame (scene mode 0x1002); the pop-up in the hidden window's picture (`PRM_WINDOW_SHOT`). The battle is lost with circle held (back to the title at f21 129): EXP stays 0, no `first_victory` |
| IS (translated image) | `docs/examples/is_tr_save_courtyard_to_card1.txt` from power-on | `journey_begins` f2 262, `first_save` f35 181 ("Saving complete." ~f35 200) |
| IS (translated image) | the same warp from a field state | `first_battle` on its first frame |
| EP, SMT IV | a store holding 3,590 / 35,990 play seconds, then 10-15 s of play | `play_1h` / `play_10h`; the other unlocks in the file kept |
| SMT IV (USA) | the story tour's `battle1` (the owner's save) | `first_victory` f4 021 (EXP 31 to 38); nothing while the save loads (EXP 0 to 31, three times) |
| SMT IV (USA) | `battle2` (from battle1's save) | `first_spend` f4 153 (450 to 442 Macca, to the Centaur), `first_ally` f4 423 (the Centaur joins), `first_victory` f5 481 (EXP 38 to 58); nothing during the game's save at the end |
| SMT IV (USA) | the owner's later save (level 6, three demons, 580 Macca) loaded with the tour's `load.txt` | `level_5` and `first_ally` at f921, when the save is in memory; nothing else |
| SMT IV (USA) | the same, the field object poked to map 41 at f1 550 (`PRM_CTR_POKE`, the map tour's warp) | `tokyo` at f1 551; the frame at f1 990 shows Tokyo's burnt-out streets |
| SMT IV (USA) | the same, with the level (99), Macca (1,000,000), the 24 stock ids and 104 demon-met bits poked at f1 560-1 580 | every level, Macca, stock and met achievement on the frame after its poke: the detectors read the right words; no scripted play reaches those values |
| IS (translated image) | `is_tr_story_to_prison.txt` + `is_tr_prison_to_school_dungeon.txt` with the boot harness to f167 500 (state), loaded as slot 0 | `velvet_room` on its first frame (area 379, Igor on screen) |
| IS (translated image) | the same scripts to f185 000 (state), then `personarm_sdl` playing the rest of the dungeon script | `first_battle` f185 654 (the first random battle), `first_victory` f188 914 (EXP 0 to 3; 270 yen won at f188 824) |
| IS (translated image), EP (JP disc 1) | those states with the protagonist's level byte poked to 99 and money to 10,000,000 (`personarm --poke-at`) | every level and money achievement on the first frame: the detector reads both discs' words; no scripted play reaches those values |
| IV: Apocalypse (USA) | new save folder with the owner's IV save copied beside it; title menu, Import SMTIV Save, A through the prompts | `iv_legacy` f5 280, when the game writes `sdds4game0.sav` (256 bytes, the IV hero's name at 0x80) |

Eternal Punishment's `first_victory` is left out: no scripted battle there is won yet (the warp battles are lost),
so its EXP word was never seen growing.

The pop-up's look is checked offscreen by `unit_test_ingame_menu_render` (`PRM_MENU_SHOTS=<dir>` writes it as a PNG).

## Adding one

Add it to the game's JSON, then its condition to the game's detector in `src/achievements/achievements.cpp` (the hosts
read the values once a frame), and check it triggers with a script or save state before shipping. Ids are never
renamed or removed: players' files keep them.
