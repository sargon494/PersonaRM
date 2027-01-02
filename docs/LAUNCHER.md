# Launcher

`launcher/` is a small Rust (eframe/egui) program: a game library that edits the game settings and starts `personarm_sdl`.
Dark theme, resizable window (minimum 480x520), no repaint loop while idle (idle CPU is 0).

## Pages

- **Library** (home): a grid of 250x348 px cards (it reflows with the window width), one per entry of `games`, with
  a summary next to the heading ("1 game · 1 ready"). A card shows the title, a platform badge (`PS1`) and a status
  with an icon (shape, not only colour): check **Ready**, ring **Set up** (no valid disc yet), cross **Game exe
  missing**. Ready cards have a **PLAY** button that launches directly; **Set up** opens the game page. With a cover the
  card shows it; without one it is the red-bar title card (a 3DS card adds a faint two-screen outline drawn in
  code). No box art is shipped. The muted line under the badge says what the game still needs ("Needs your disc
  image", "Needs your .3ds cartridge image", "First PLAY prepares it (about 15 s)", the last one with the Native engine only), otherwise its playtime.
- **Game page**: a one-line explanation (pick the `.cue` or `.chd` of your own disc image or let **Find my discs** do it, Japanese and/or US release; the
  Language option chooses which disc boots; a game released only in Japan, *Innocent Sin* (docs/INNOCENT_SIN.md), shows the
  Japanese field only and boots it whatever the language), the discs, language, text speed, cover picker and PLAY. Every path
  field shows its state, validated on each edit: check found, cross file missing, dash not set.
- **Discs, zero setup**: the launcher reads the disc itself (`launcher/src/disc.rs`), nobody has to understand `.cue`
  files. It reads the data track of a `.cue`, `.bin`, `.iso` or `.chd` (ISO 9660 volume, `SYSTEM.CNF`, `BOOT` line: a few
  sectors, never a whole-disc hash; a `.chd` is a MAME compressed CD image, read with the `chd` crate, and the game reads
  it with libchdr) and shows the serial and region: `SLPS-02785` Japan disc 1, `SLUS-01158` US, `SLPS-02100` *Innocent Sin*.
  The library has one entry per game; an older `launcher.json` gets the new built-in entries added on load.
  `SLPS-02786` (Japan disc 2, the Sumaru TV promo) is labelled and never put in the game slot.
  **Find my discs** (game page) scans Downloads, Documents and Desktop (and the same under OneDrive) four folders
  deep, plus any folder added with **Search a folder...** (kept in `scan_dirs`), on a background thread (20 s cap;
  Downloads with several discs takes well under a second), lists "Persona 2: Eternal Punishment - US (SLUS-01158)"
  and fills the empty (or missing) Japanese / English fields. The same search runs once automatically on the
  first launch when no disc is set (`scanned` in `launcher.json`). Browsing to a file shows the verdict where
  "found" used to be: "US release (SLUS-01158)", "Not Persona 2 (found SLUS-00xxx)", "Disc image incomplete
  (missing X.bin)" (also: file not a whole number of sectors, fewer sectors than the volume or the cue say).
  Results are cached by path in `disc_cache` of `launcher.json`, valid while the size and mtime of the cue and its
  files are unchanged. Hidden `--find` forces the search (used for the screenshot).
- **Settings** (gear + "Settings" in the header): shared options in two columns (one when narrow), each technical
  option with a one-line hint (renderer, resolution, frame rate; widescreen is tagged EXPERIMENTAL), plus
  **Reduce motion**. All fit at the default window size; scroll bars are thin and always visible.

Keyboard: Tab / arrows move focus (red focus ring, the same as with a [controller](#controller)), Enter plays (or opens Set up) on a focused card, Esc goes back
from the game and settings pages. The header shows `Release vX.Y.Z` (`PRM_VERSION` or the crate version).

## Shin Megami Tensei IV (3DS)

A third card, badge `3DS`, for the player's own decrypted cartridge image (`.3ds` / `.cci`) of the US release
(title `00040000000E5C00`) or the Japanese one (`0004000000088A00`), and a fourth, **Shin Megami Tensei IV:
Apocalypse**, for its US (`000400000019A200`) or European (`00040000001A6B00`) release. The launcher identifies an
image with `personarm_ctr info --json` (next to the launcher; cached like discs). Each card has one image field
(`discs.en`); the image's title id says which release it is (`ctr_image_title`), and each title has its own folder
(`ctr/<title>`: its prepared code and its saves). **Find my discs** also finds `.3ds` / `.cci` files and fills an
empty field, the US release first; an image of the other card's game gets "set it on its own page". The
enhancements are the US SMT IV's only (they hook into its code); the other releases' pages say so.

The game page starts with a **First time** checklist until the image is set and, for Native, the game was prepared on this PC
(`ctr_prepared`: `native/smt4.dll` exists): pick the image, play. With Native the list also has PLAY preparing the game
(once, about 15 s, nothing to install).
Then the image field and the sections **Engine**, **Display** (**Window scale**, `--scale`; Default = the runtime's own
setting; fullscreen is F11 in the game, there is no flag or setting for it; Screens; Internal resolution),
**Enhancements**, **HD textures**, **Sound** (**Mute**, the same switch as Settings > Mute, adds `--mute`), **Controls**, **Files** (the
saves folder with **Open folder** and [**Import a save**](#import-a-save-3ds), the cover), Problems and Playtime.

**Controls** (`ctr.keys` / `ctr.pad` in `launcher.json`, both engines): each 3DS input (A, B, X, Y, L, R, Start,
Select, the D-pad, the circle pad's four directions) has a key, set by clicking it and pressing a key (Esc cancels;
Shift, Ctrl and Alt alone count), and a controller button picked from a list (the launcher reads no controller; the
circle pad is the left stick, touch is the left mouse button on the bottom screen). Defaults: circle pad W A S D,
A / B / X / Y on L / K / I / J (the console's diamond), L / R on Q / E, Start / Select on Enter / Backspace, D-pad on
the arrow keys; controller buttons by their Xbox letters (A = bottom). A key or button another input has swaps places
with the old one, so none is on two inputs (`bind_ctr_key`, `bind_ctr_pad`; a hand-edited `launcher.json` that shares
one gets a red line, `ctr_conflicts`). Refused: Esc, F1, F5, F8, F9, F10, F11 (the windows keep them) and Guide (it
opens the menu). **Reset to defaults** puts them all back. A **Pause menu** row says how each engine opens its menu:
Classic Esc or Home / Guide, Native Esc, Guide or Start + Select. Written at each PLAY into `settings.toml`'s `[keys]`
and `[pad]` tables (`ctr_controls`, `toml_set_in`; Classic's other entries there, ZL / ZR and the C-stick, are kept),
so a change made in Classic's own menu to one of these is replaced at the next PLAY.

Options written to the runtime's `settings.toml` before each PLAY (only these keys and the controls above; everything
else in the file, such as volume or what the player changed in its menu, is kept; `toml_set` in `launcher/src/model.rs`):

| Launcher | Key | Default |
|---|---|---|
| **Screens**: Auto, Top over bottom, Side by side, Big top small bottom, Top screen only, Single screen (Native only; Classic gets `large_top`) | `layout` | Auto: with widescreen `single` (Classic: `top_only`), else `stacked` (the runtime's default) |
| **Bottom screen**, with Single screen: size and corner | `[native]` `overlay_size`, `overlay_corner` | `medium`, `bottom_right` |
| **Internal resolution** 1x-8x | `resolution` | 3x (the runtime's default) |
| **Movies**: Sharp, Smooth, Off (square pixels) | `movie_filter` | `sharp`; read by Native's GPU renderer only |
| **Widescreen** (below) | `top_shape` | `console` (5:3); `wide16x9` / `wide21x9` with widescreen |
| **HD textures** (below) | `texture_packs` | `true` (Classic's own default) |
| **Dump textures** (below) | `dump_textures` | `false`; read by Native only |

The runtime has no fullscreen-at-start, vsync or frame-limit setting, so the launcher offers none. F9 / F10 in the
game still change the screens until the next PLAY.

**Enhancements**, all off by default: **Widescreen** Off / 16:9 / 21:9 (a wider 3D view, Hor+, shows from the next
scene change), **EXP** and **Macca** x2 / x3 / x5 (EXP for the hero and the demons from battles; only gains are
multiplied), **Easy recruit** (every negotiation check goes the player's way). For Classic the code behind them
is in the program (`games/smt4/engine/src/smt4.rs`); for Native every preparation compiles it in (`games/smt4/overrides`, and `kCodePatches` in `src/ctr/prepare.cpp` for places
that are not function entries) and does nothing until its control byte is written; the launcher turns them on as
cheats in `<data>/ctr/<title>/data/cheats/<title>.txt` (`smt4_cheats`, `cheats_merge`): its own named entries are
replaced at each PLAY, the player's other cheats are kept. So toggling one never re-prepares the game; the overrides and patches are part of the preparation's key.

**Autosave** (SMT IV USA and Japan, Apocalypse USA, under FILES; `ctr.autosave`, on by default): "Autosave on a new map, every 5
minutes and on quit", written as `[native]` `autosave` (docs/CTR_RUNTIME.md, "Autosave"). Native only. Backups leave
the autosave file out.

**HD textures** (`ctr.hd_textures` / `ctr.dump_textures` in `launcher.json`): **Use the texture pack** on/off, the
pack found in `<data>/ctr/<title>/data/mods/<title>/textures/` (its name from `pack.json`'s `name`, else its
`description`; how many PNGs, normal maps not counted, and their size; walked at most every 2 s, `pack_info`), **Open
textures folder** (made if missing) and one line on how to add a pack. That folder is the one Classic reads (its mods
folder, as Luma3DS and the emulators lay mods out) and Native reads it first too (docs/CTR_GPU.md, "Texture packs"),
so one pack serves both engines; Classic draws it only with its hardware renderer. **Dump textures** (tagged
DEVELOPERS, off by default) makes Native write each texture it draws to `data/dump/textures/<title>/`, to repaint for a
pack. The UI names no emulator: packs are "made for SMT IV (USA)".

**Report a problem** (under PROBLEMS) writes `logs/problem-report-<game>-<time>.zip` and shows it in the file
manager: `about.txt` (launcher version, OS, the options above), the runtime's log and the previous one, the game's
output (`logs/personarm_sdl.log`), `logs/prepare.log`, `settings.toml` and the cheat file. Never saves, states, the
image or anything built from it (`ctr_report`, tested). There is no in-game F5 report: the runtime gives the game
program no key or screenshot hook, and F5 is its save state.

**PLAY** on Classic starts the game at once (it compiles the game's code itself as it starts). On Native, the first time, it prepares the game on this PC (docs/CTR_RUNTIME.md, milestone 0; about 15 s, nothing to
install): `personarm_ctr prepare <image> --out <data>/ctr/<title>/native --low-priority` on a background thread,
shown as a bar with the step name and the total percent (no stripes with Reduce motion), with **Cancel** (ends the whole process tree). The
recompiler shipped next to the launcher writes the game's code as C, and `personarm_ctr` compiles it with libtcc into
`native/smt4.dll` (`.so` on Linux); the C is deleted after. Every line goes to `logs/prepare.log`; an `error:` line
is shown in red with the log's path and an **Open the log folder** button. A finished preparation is reused (the next PLAY skips both steps in 0.1 s) until
the image, the recompiler, our `recomp.h`, the compiler or the enhancements change.

The first PLAY after updating from a version that built the game with git, Rust and gcc deletes that version's
`<data>/ctr/<title>/build` folder (1.8 GB, `remove_old_build`; only that folder, never `data`); Native says so at the top
of `logs/prepare.log`.

Then the game runs through the watcher like Persona 2: the prebuilt program next to the launcher,
`smt4 <image> --data <data>/ctr/<title>/data [--mute] [--scale n] [the entry's args]`,
with its working folder and `APPDATA` (Linux: `XDG_CONFIG_HOME`) set to `<data>/ctr/<title>`, because the runtime
keeps its `zakuro/settings.toml` there whatever `--data` says. Saves, cheats and states are under `data`. The watcher
writes the options above into those files just before it starts the game (`ctr_apply`); if that fails it says so in
`logs/personarm_sdl.log` and starts the game anyway.

**Engine** (game page, `ctr.engine` in `launcher.json`): **Classic** (default, the program above) or **Native (new)**,
our own runtime (docs/CTR_RUNTIME.md, docs/CTR_IO.md). Native runs the preparation above, then the watcher starts
`personarm_ctr run <image> --native <native/smt4.dll> --data <data>/ctr/<title>/data --window [--mute] [--scale n]
[the entry's args]` (`ctr_native_args`). The same `--data`, so saves (`data/user`) carry over between the engines.
It reads the same `settings.toml` and cheat file `ctr_apply` writes, so Screens, Widescreen and the other enhancements
apply there too (F11 / Alt+Enter fullscreen, F9 / F10 layouts), and so does Internal resolution: Native draws on the
host GPU at that resolution (docs/CTR_GPU.md; software, at the console's, when no GPU device can be made). Esc opens
its pause menu. After the run the launcher reads back what that menu (or
Classic's own) changed in `settings.toml` and the cheat file (layout, Widescreen, window size, controls, EXP / Macca /
Easy recruit; `ctr_read_back`, tested), so the next PLAY keeps it. A runtime error (cannot load the library, an image it cannot open, a stop in the game)
goes to `logs/personarm_sdl.log` and is shown when the launcher reopens, as for Classic.

## Playtime

The windowless watcher (`PersonaRM --run`) that waits for the game records every session in `playtime.json`
(`launcher/src/playtime.rs`): start, duration, whether the game exited with status 0, and the serial of the disc
that was launched (read from the disc, so Japan and US are told apart). The game is the library entry whose
`serials` contain it. Per game: total time, sessions, longest, first/last played, the same per disc serial, and the
last 50 sessions. Sessions under 10 s (crash on start, quick quit) add no time and are only counted as "quick quits";
a crash or non-zero exit still records its session. The file is written atomically (temp file + rename).
A missing file (old launcher) is empty; an unreadable one is kept as `playtime.json.corrupt` and the stats restart.
It is **wall time while the game process is open**: time paused by "Pause when unfocused" still counts (the host has
no channel to the launcher; adding one was not worth it). If the watcher itself is killed, that session is lost.

UI: each library card has a muted line ("12 h 30 min · last played yesterday", or "Not played yet"). The game page
ends with a **Playtime** section (totals, average, per-version split, recent sessions with relative dates, **Show all**,
and **Reset playtime...** which asks for confirmation). Relative dates use the local time zone (today, yesterday,
N days ago, then the date after 30 days). Nothing repaints while idle.

## Controller

The whole launcher works with a controller (`launcher/src/pad.rs`): D-pad or left stick move, A / Cross selects, B /
Circle goes back like Esc, LB / RB turn the pages (library, achievements, settings), Start plays the focused card or
the open game. A line at the bottom names the buttons while a controller is in use, in its own words (Xbox,
PlayStation, Nintendo by position). A held direction repeats after 0.4 s, 11 times per second; the stick counts past
half way.

- **One focus.** The buttons become the keys egui already understands (arrows, Space, Esc), so keyboard and controller
  share one focus. For both, the focus starts on the page's first control (the game page: PLAY), comes back to where
  it was when a page, list or dialog closes, stays inside an open list or dialog, and scrolls into view. A page does
  this with `pad::follow(ui)` at the end of its scroll area, `pad::home(&response)` on the control to start on, and
  `pad::pick` for the entries of a drop-down list.
- **Mouse.** Moving it hides the focus ring and the button line; the next press shows them again in the same place and
  does nothing else.
- **Safety.** Buttons already held when the window gets the focus (or a controller is plugged in) count only after
  their release. Without the focus nothing counts. While a hotkey waits for its key only B works, and cancels. Questions
  (restore a backup, reset the playtime) start on Cancel, and the focus never moves to the update banner by itself.
- **Reading it.** A thread uses the `SDL3.dll` / `libSDL3.so.0` that ships next to the launcher, loaded when the window
  first gets the focus, so every controller the games know works here too. Without that file the launcher runs as
  before. The thread sleeps while the window has no focus, looks for a new controller once per second while there is
  none, and reads 60 times per second with one; the window repaints only for a press.
- **Limits.** The system's file picker (Browse, Search a folder) and text fields still need a mouse or keyboard.

`cargo test` drives every page with a controller and no window (`launcher/src/pad/tests.rs`): each control is reached
with the D-pad alone and each list, checkbox, slider and choice is changed. With SDL3 next to the test program,
`cargo test reads_a_controller -- --ignored` checks the reader with a virtual controller.

## Import a save (3DS)

Game page > Files > **Import a save...** (`src/import.rs`) copies a save from another 3DS emulator (Azahar, Citra,
Lime3DS and other forks with the same folders). It needs the cartridge image set: that says which release is played.

| | Folder |
|---|---|
| theirs | `<user folder>/sdmc/Nintendo 3DS/<id0>/<id1>/title/00040000/<low id>/data/00000001/` |
| ours, both engines | `%APPDATA%\PersonaRM\ctr\<title>\data\user\savedata\<title>\` |

Both hold the games' own files, `sdds4game<n>.sav`, unchanged. The user folder is one per emulator under `%APPDATA%`
(Linux: `$XDG_DATA_HOME`, and each Flatpak app's `data`); all of them are looked at, so a fork needs no entry. A
portable emulator, or one with its SD card elsewhere: **Choose a folder**, the emulator's or any one from there down
to the save. The four titles never touch extra data for their saves, so nothing else is copied.

| Low id | Title |
|---|---|
| `000e5c00` | Shin Megami Tensei IV, US |
| `00088a00` | Shin Megami Tensei IV, Japan |
| `0019a200` | Shin Megami Tensei IV: Apocalypse, US |
| `001a6b00` | Shin Megami Tensei IV: Apocalypse, Europe |

Refused, with the reason: another release or game than the image; files loose, without the folders that tell the
release; any other file in the folder; a file whose header (`DDS4GAME`, and at 0x0C the size less 0x80) does not fit
its length; a real console's save image (`00000001.sav`, encrypted); and while the game runs (the watcher holds
`ctr/<title>/running.lock`; a game started by hand from a command line does not).

The yes lists each slot with its date and size: a slot the other save has replaces ours, our other slots stay. Then:
a backup into the title's set under Settings > **Backups** (made also when backups are off, and compared with the
save), the new files written and read back in `data/import.tmp`, and each one renamed over the old one; if one
fails, those already replaced go back. The backup rotates like the others. The other emulator's folder is only read.

Checked: an SMT IV (US) save made by the game here, laid out as above, imported by this code and loaded from the title
menu with the Native engine. Not tried: a save written by another emulator, and any save of the other three titles
(their names come from the games' code, the header from the one file IV: Apocalypse wrote here).

## Motion

Snappy, 70-180 ms, ease-out, drawn with egui's `animate_bool_with_time_and_easing` and a time tween: page change
(28 px slide + fade), card hover/focus (lift, red bar grows), PLAY hover/press, update banner slide-in. Repaints are
requested only while something moves, so idle CPU stays 0. `"reduce_motion": true` in `launcher.json` (or the
Settings checkbox) makes every transition instant.

Hidden arguments for screenshots: `--page game|settings`, `--focus` (focus the first card) and `--shot <png>`
(saves the window's own pixels and quits). Without any window: `PRM_SHOT_DIR=<folder> cargo test shots -- --ignored`
renders the library and game pages offscreen (egui headless plus a small CPU rasterizer, test-only) into that
folder, with every file it touches in a temp folder.

## Adding a game

Only a data change in `launcher.json` (`games`); all fields except `name` and `serials` are optional:

```json
{ "name": "...", "platform": "PS1", "serials": ["SLPS-00000"], "discs": {"ja": "D:/discs/p2.cue"},
  "cover": "D:/covers/p2.png", "exe": "path/to/runner", "args": ["--extra"] }
```

`exe` empty means the shared `personarm_sdl`; `args` are appended after `<cue> --settings ... --renderer ...`.
Old files without `platform`, `cover`, `exe` or `args` still load (`platform` defaults to `PS1`). Only
Persona 2: Eternal Punishment ships in the default list.

## Build

```
cd launcher
cargo build --release        # launcher/target/release/PersonaRM(.exe)
cargo test                   # settings merge and command-line tests
```

Put `launcher` next to `personarm_sdl`, or use the CMake target (needs `cargo`, `-DPRM_WITH_SDL3=ON`):

```
cmake --build build --config Release --target launcher
```

If `personarm_sdl` is not next to the launcher, pick it under Settings > **Game executable**.

## Files

| file | content |
|---|---|
| `%APPDATA%\PersonaRM\launcher.json` | launcher config: game library (name, platform, serials, disc `.cue` per language, cover, exe, args), `personarm_sdl` path, renderer, internal resolution |
| `%APPDATA%\PersonaRM\playtime.json` | playtime per game (see Playtime); separate from `launcher.json`; a damaged file is moved to `playtime.json.corrupt` and the stats restart |
| `%APPDATA%\PersonaRM\PersonaRM\settings.json` | the game's settings ([SETTINGS.md](SETTINGS.md)); the launcher changes only its keys, every other key is preserved |
| `%APPDATA%\PersonaRM\logs\personarm_sdl.log` | stderr of the last game run |
| `%APPDATA%\PersonaRM\logs\prepare.log` | every line of the last 3DS preparation |
| `%APPDATA%\PersonaRM\ctr\<title>\` | 3DS: `build` (the prepared program, about 1.8 GB), `data` (saves), `zakuro\settings.toml` |

Linux uses `$XDG_DATA_HOME` (default `~/.local/share`) instead of `%APPDATA%`. Disc paths are set by the user
in the UI; nothing is hard-coded.

## Play

The language picks the disc (Japanese or English). Play writes the settings, then runs
`personarm_sdl <cue> --settings <settings.json> --renderer <r> [--resolution-scale <n|auto>]`. Renderer and
resolutions above 4x (or `auto`) exist only on the command line. `--resolution-scale` is omitted above 60 FPS
(the host rejects it with frame interpolation).

While the game runs the launcher window is hidden (no taskbar button, not in Alt-Tab, never takes focus) and
returns when the game exits. A non-zero exit shows the last stderr lines. The game gets `PRM_LAUNCHER=1`: its in-game
menu (docs/SETTINGS.md) then offers "Back to the launcher" (exit 0), and its Quit exits with 3, which closes
everything: the launcher does not come back and the session counts as a normal end. Settings changed in that menu
are written to the same `settings.json`, so this page shows them next time.

## Look

The window uses the colours and fonts of the project site (`site/styles.css`): ink black `#07070b`, paper
`#ece8e1`, muted `#9b98a3`, red `#d7172a` / `#ff3347`, square corners, the logo in the header and as the window
icon. Fonts are Barlow and Barlow Condensed (SIL OFL 1.1, subset to Latin, 21 KB each; licence in
`launcher/assets/OFL-Barlow.txt`). The site's Bodoni Moda display face is not embedded (about 300 KB). The
logo is a 256 px copy of `site/assets/logo.png`.

## Updates

On start (setting **Check for updates on start**, default on, stored in `launcher.json` as `check_updates`) a
background thread makes one request to `https://api.github.com/repos/sargon494/PersonaRM/releases/latest`
(User-Agent `PersonaRM-launcher`, 5 s timeout, silent when offline). If the release tag is newer than the
launcher's version, a banner "Update available vA to vB" with an **Update** button appears. The UI never
polls: nothing runs until the request returns or you click.

**Update** downloads `PersonaRM-<tag>-windows-x64.zip` (Linux: `PersonaRM-<tag>-linux-x64.tar.gz`) and its `.sha256`, only from `https://github.com` or
GitHub's release CDN (`objects.githubusercontent.com`, `release-assets.githubusercontent.com`), using the URLs
from the API answer; every redirect hop is checked against the same list. The zip is refused unless its SHA-256
matches the `.sha256` file. It is extracted to `.prm-update/` next to the launcher (entries that would leave
that folder are refused, and the zip must contain the launcher itself), then each file is swapped in: the old
file is renamed to `<name>.old` (Windows lets a running exe be renamed, not overwritten), the new one is moved
in, and if any step fails everything is rolled back. The launcher then restarts itself; on the next start the
`.old` files are deleted (the list is in `.prm-update-old.txt`, so no other file is ever deleted). Only files
that are inside the zip are replaced: `launcher.json`, settings, saves and memory cards are never touched.
On Linux the `.tar.gz` is unpacked the same way (plain files and folders only, links refused) and keeps the
executable bits. The check is skipped when the release has no archive for the platform.

Test it without GitHub (debug builds only; release builds ignore these variables):
`PRM_UPDATE_API=http://127.0.0.1:<port>/release.json` points the check at a local server whose JSON uses
`http://127.0.0.1:<port>/...` download URLs, and `PRM_UPDATE_AUTO=1` applies the update without the click.

## Releasing

1. Make sure `main` is green and the version you want is not already released.
2. Tag and push: `git tag v0.2.0 && git push origin v0.2.0` (tags must look like `vX.Y.Z`).
3. `.github/workflows/release.yml` builds on Windows and on Ubuntu 22.04 (`personarm_sdl` with SDL3,
   `personarm_native` with TinyCC, the launcher with the tag baked in as its version), runs the launcher tests,
   packages with `scripts/package-release.ps1` / `scripts/package-release.sh` and creates the GitHub Release with
   both archives and their `.sha256`. A manual run (Actions, Release, Run workflow, with a
   tag name) creates a **draft** release instead: review it and publish it by hand.

The zip `PersonaRM-vX.Y.Z-windows-x64.zip` contains `PersonaRM.exe` (and `launcher.exe`, see below), `personarm_sdl.exe`, `SDL3.dll`,
`personarm_native.exe`, `libtcc.dll` (TinyCC, LGPL; licence and source offer in `licenses/`), `personarm_ctr.exe` and the
3DS game recipe `games/smt4/` (`Cargo.toml`, `Cargo.lock`, `build.rs`, `src/main.rs`: source that prepare builds on the player's PC),
`README.md`, `LICENSE`, `docs/LAUNCHER.md`, `docs/SETTINGS.md` and `docs/NATIVE_CODE.md`. It never contains game data,
BIOS files or recompiled game code (the release build does not set `PRM_RECOMP_GENERATED_DIR`; `scripts/check-release-files.ps1`
fails the release on any file outside that list, and names first any `code/`, `port/`, `target/` folder, `.a`/`.c`/`.o`
file or `.3ds`/`.cci`/`.cxi` image).

The Linux archive `PersonaRM-vX.Y.Z-linux-x64.tar.gz` (flat, no top folder: unpack it into a folder of its
own) contains `PersonaRM`, `personarm_sdl`, `personarm_native`, `personarm_ctr`, `libSDL3.so.0`, `libtcc.so`, `games/smt4/`, the same docs and
`licenses/`, and is checked by `scripts/check-release-files.sh`. The programs find the two libraries next to
themselves (RUNPATH `$ORIGIN`). Built on Ubuntu 22.04, so it needs glibc 2.35 or newer. Only a
published (non-draft, non-pre-release) release counts as "latest" for the updater.

Linux also gets `PersonaRM-vX.Y.Z-x86_64.AppImage` (`scripts/package-appimage.sh`: the same files as the tar.gz,
checked by the same script) with its `.sha256`, and every archive gets a build provenance attestation. The
Windows executables carry version info stamped from the tag (`-DPRM_VERSION`). How players check a download, and
what to do when an antivirus flags it: [RELEASES.md](RELEASES.md).

### Rename: `launcher.exe` -> `PersonaRM.exe`

Installs from v0.1.x-v0.2.2 run `launcher.exe`, and their updater refuses a zip that lacks that exact name. So the
zip ships the same binary twice, as `PersonaRM.exe` and `launcher.exe`, and the update swaps both in. When the new
binary is started as `launcher.exe` and `PersonaRM.exe` is next to it, it starts `PersonaRM.exe` with the same
arguments and exits, so users land on the new name (old shortcuts keep working). The game watcher (`--run`) and the
restart after an update use `PersonaRM.exe` whenever it exists.

The zip still carries `launcher.exe` so that installs from v0.2.2 and earlier can update. On start (Windows) `PersonaRM.exe` points
Desktop, Public Desktop (if writable) and Start Menu shortcuts that target that `launcher.exe` at itself, then deletes it (retried on the next start if it is in use).

`launcher.exe` can be dropped from the zip (and from `scripts/check-release-files.ps1`) once nobody is still on a
pre-rename version: ship at least two releases with both names, so every install gets one update that carries
`PersonaRM.exe` and runs under it from then on, and drop it in a later one. An old install that skips straight over
that window can no longer self-update and must download the zip by hand.
