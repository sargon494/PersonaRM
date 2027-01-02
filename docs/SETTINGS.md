# Settings file

`personarm_sdl` reads one JSON settings file. The format is game-agnostic so a launcher (any language)
can read and write the same file. Implementation: `src/host/settings.{h,cpp}`.

## Location and precedence

- Default: `<per-user config dir>/PersonaRM/settings.json` (`SDL_GetPrefPath("PersonaRM", "PersonaRM")`:
  `%APPDATA%\PersonaRM\PersonaRM\` on Windows, `~/.local/share/PersonaRM/PersonaRM/` on Linux,
  `~/Library/Application Support/PersonaRM/PersonaRM/` on macOS).
- `--settings <path>` overrides the location. A missing file is not an error (defaults).
- Precedence: **defaults < settings file < command line**. `--save-settings` writes the effective result
  (file + command line, defaults filled in) back to the file.
- Writing is atomic (`<file>.tmp` then rename). **Unknown keys are preserved** at every level, so a
  launcher can keep its own sections (e.g. `"launcher": {...}`) and the host will not drop them. A launcher
  must do the same: read, change only its keys, write the whole document back.
- A bad file never stops the game: a malformed document or an invalid value logs `[settings] ...` to stderr
  and that value falls back to its default.

## Schema (version 1)

```json
{
  "version": 1,
  "video": {
    "window_mode": "windowed",
    "window_scale": 3,
    "integer_scaling": false,
    "show_status_icons": true,
    "aspect": "4:3",
    "vsync": false,
    "fps_target": 60,
    "renderer": "software",
    "resolution_scale": 1,
    "fast_forward_max": 4,
    "widescreen": "off",
    "widescreen_edges": "off",
    "fmv_fill": "off",
    "fmv_quality": "enhanced",
    "pgxp": false,
    "texture_filter": "off",
    "true_color": false
  },
  "audio": { "master_volume": 100, "mute": false },
  "general": { "pause_on_focus_loss": true, "language": "ja", "save_dir": "", "achievements": "on", "autosave": true },
  "input": {
    "keyboard": { "cross": ["X"], "start": ["Return"], "select": ["Backspace", "Right Shift"] },
    "gamepad":  { "cross": ["a"], "l2": ["lefttrigger"] },
    "hotkeys":  { "save_state": "Ctrl+S", "encounter_rate": "F1", "quit": "Escape" },
    "gamepad_hotkeys": { "modifier": "touchpad", "save_state": "rightshoulder" },
    "glyphs": "auto",
    "vibration": 50
  },
  "game": {
    "SLPS-02192": {
      "memcard1": "C:/saves/p2ep-1.mcd", "memcard2": "",
      "text_speed": "fast", "encounter_rate": "reduced", "skip_fmv": true, "battle_speed": 2, "fast_loading": true, "mods": "C:/mods", "recomp": false
    }
  }
}
```

`version` is an integer. A file with a higher version than the host knows is still read (known keys
as-is, unknown ones preserved) with a warning.

### video

| key | values | default | status |
|---|---|---|---|
| `window_mode` | `windowed`, `fullscreen` (exclusive, desktop resolution), `borderless` (desktop-sized) | `windowed` | honoured; Alt+Enter toggles windowed and the configured mode (borderless if the configured one is windowed) |
| `window_scale` | integer 1..8; window = 320x240 x scale | 3 (960x720) | honoured |
| `integer_scaling` | bool; largest whole multiple of the picture that fits, else plain fit | false | honoured |
| `show_status_icons` | bool | true | small semi-transparent badges in the top-right corner of the window while a gameplay trick is active (`ENC OFF`/`ENC 1/2`, `BTL x2`/`x3`, `FMV >>`, `TXT >>`/`>>>`) and `FF >>` while fast-forward is held. Host overlay only: never in `--screenshot`, `--dump-dir` or the interpolator. The short message shown for 2 s when F1-F4 change an option is always on |
| `aspect` | `4:3`, `stretch` (fill the window) | `4:3` | honoured |
| `vsync` | bool | false (the launcher writes `true` unless you turn it off) | honoured (tear-free) whenever the pictures come no faster than the display takes them; ignored with `--unthrottled`. With interpolation the pictures are paced to the vblanks (see below) when `fps_target` is `"display"` or equals the display's rate; 90/120 on a faster display keep their rate on the timer with vsync on (`[video] ... vsync on (timer-paced)`: paced to a 200 Hz display they needed a CPU replay per vblank, missed a third and stuttered); above the display's rate (90/120 on 60 Hz) vsync is off (`vsync off (fps_target above this display's rate)`), because it would slow the game down |
| `fps_target` | `30`, `60`, `90`, `120`, `"display"` | 60 | the pictures presented per second; the game always runs at 60 Hz (game speed and audio never change). `60` = native; `30` = every other frame is presented (low-end PCs, battery; the skipped frame's host conversion is skipped too); `90` = frame interpolation, 3 pictures per 2 game frames (interpolation phases 0, 2/3, 1/3); `120` = interpolation, 2 per frame; `"display"` = interpolation at the refresh rate of the display the window is on (144, 143.96, 165, 59.94... as SDL reports it; read again when the window moves to another display or its mode changes; 60 when unknown), for example 2.4 pictures per game frame at 144 Hz. Same as `--interp N` / `--interp display` (`--interp 0` = 60). Interpolation is display only and one game frame late |

**Display rate and vsync.** `fps_target` `"display"` without vsync paces the pictures with a timer at the
display's rate (picture i shows game time i × 60 / rate frames: even motion at any rate, no drift over hours,
but the timer is not locked to the vblanks, so it can tear). Each in-between picture is a replay of the frame on
the CPU; when they do not all fit in a frame (a 200 Hz display, a slow CPU), the late ones are dropped, so the game
and its audio keep full speed and fewer pictures are shown. With `vsync: true` the display takes one picture per vblank, so each picture is given the game time of its own vblank, one
refresh period after the previous one, and is presented 2 periods ahead: the swap queue then absorbs an emulated
frame that takes longer than a period. The game clock is still the wall clock (a frame is emulated when a
picture's vblank passes it; more than 6 frames behind, after a stall, the debt is dropped), so game speed, audio,
fast-forward, battle speed and pause behave as before. `--stats` adds `refresh=` and `missed=` (gaps between
presents over 1.5 refresh periods) in these modes. Not handled: variable refresh (G-Sync / FreeSync) is treated
as its maximum rate; the reported rate is trusted (if the panel really runs slower, the picture times follow the
blocked presents, if faster an occasional vblank repeats a picture); vsync adds about 2 refresh periods of latency.
| `renderer` | `software`, `gpu` | `software` | same as `--renderer`. `gpu` draws the scaled picture on the host GPU (SDL_gpu; D3D12 on Windows), see [GPU_RENDERER.md](GPU_RENDERER.md); where it cannot start, the software renderer runs with a log line |
| `resolution_scale` | integer 1..9, or `"auto"` | 1 | internal resolution (display only); same as `--resolution-scale`. Software renderer: 1..4 (larger values and `auto` fall back to 1..4 with a warning) and 1 while `fps_target` > 60 (warning). `gpu`: 1..9, also with interpolation; `auto` = enough lines and columns for the desktop at the picture's aspect (max(ceil(height / 240), ceil(height × W / H / 320)), at most 9: 4:3 1080p 5, 1440p 6, 2160p 9; 16:9 1080p 6, 1440p 8). A larger value supersamples: less shimmer on fine textures, see [GPU_RENDERER.md](GPU_RENDERER.md#scale-up-to-9x-4k-tvs) |
| `fast_forward_max` | integer 2..16 | 4 | fast-forward speed cap (x real time), see [Save states and fast-forward](#save-states-and-fast-forward) |
| `widescreen` | `off`, or `W:H` at least 4:3 (`16:9`, `21:9`, ...) | `off` | honoured; same as `--widescreen`. Wider 3D view (GTE hack) shown at W:H; 2D-only and FMV frames stay 4:3 (movies: see `fmv_fill`); dialogue boxes, text and portraits over 3D keep 4:3 proportions. See [WIDESCREEN.md](WIDESCREEN.md) |
| `widescreen_edges` | `off`, `glow` | `off` | same as `--widescreen-edges`. With `widescreen` on: the black void beside a room stays black (`off`) or gets a dim blur of the room that fades out (`glow`; display only, both renderers). See [WIDESCREEN.md](WIDESCREEN.md#room-edges-videowidescreen_edges) |
| `fmv_quality` | `original`, `enhanced` | `enhanced` | same as `--fmv-quality`. `enhanced`: movies are shown from a second, display-only decode of the game's MDEC data (float IDCT, smooth 4:2:0 chroma, light deblocking, Catmull-Rom upscale to the window); `original`: the PS1 picture, exactly as before. The game, VRAM, save states and frame dumps are the same either way. Both renderers, `fmv_fill`, interpolation and `--screenshot`. See [MOVIES.md](MOVIES.md) |
| `fmv_fill` | `off`, `zoom`, `stretch` | `off` | same as `--fmv-fill`. With `widescreen` on: movies (24 bpp frames) keep 4:3 with side bars (`off`), fill the window width with the top and bottom cropped (`zoom`; keeps letterboxed pictures and subtitles when they fit) or are stretched to W:H (`stretch`). Other screens are not affected. See [WIDESCREEN.md](WIDESCREEN.md#movies-videofmv_fill) |
| `pgxp` | `true`, `false` | `false` | same as `--pgxp`. PGXP-style vertex precision: 3D vertices at the GTE's sub-pixel positions and perspective-correct textures, so scenery no longer wobbles when the camera moves. Display only. `resolution_scale` 2 or more (or `auto`), either renderer (perspective-correct textures with `gpu` only); ignored at 1x (log line). See [PGXP.md](PGXP.md) |
| `texture_filter` | `off`, `smooth`, `smooth_mip` | `off` | same as `--texture-filter`. `smooth`: 3D textures are sampled bilinear (after the palette, inside each polygon's texels and the texture window, transparent texels left out); `smooth_mip`: also averaged over each pixel's footprint where a texture is drawn smaller than its texels (roofs, bushes, far detail stop shimmering). Sprites, text and HUD stay sharp. Display only, `resolution_scale` 2 or more, either renderer; ignored at 1x. See [GPU_RENDERER.md](GPU_RENDERER.md#texture-filtering---texture-filter) |
| `true_color` | `true`, `false` | `false` | same as `--true-color`. Primitives keep their full 8-bit colour (no 15-bit floor, no dithering) and semi-transparency blends at that precision: smooth gradients without the dither pattern. Display only, `gpu` renderer at 2x or more; ignored otherwise (log line). See [GPU_RENDERER.md](GPU_RENDERER.md#true-colour---true-color) |

### audio

`master_volume` integer 0..100 (default 100), `mute` bool. Both honoured (stream gain).

### general

| key | values | default | status |
|---|---|---|---|
| `pause_on_focus_loss` | bool | true | honoured: when the game window loses focus, emulation pauses and audio goes silent; both resume on focus. The window is never minimized and never steals focus |
| `save_dir` | directory path | `""` | honoured: memory card directory. With a recognised disc and no explicit `memcard1`, slot 1 is the disc image's own card `<save_dir>/<serial>-<boot EXE hash>-1.mcd` (created if missing; the 16 hex digits also name the native code cache, so two images of one game, such as Innocent Sin Rev 1 and the fan-translated image, keep separate cards: a translated save does not load on Rev 1). A card from older builds, `<save_dir>/<serial>-1.mcd`, is copied to that name the first time (logged; the old file is kept, never moved or deleted), so existing saves carry over, and with two images of a game each gets its own copy. Slot 2 and explicit `game.<serial>.memcard1/2` are unaffected / win. Save states go to `<save_dir>/<serial>.state<N>` (settings directory when empty) |
| `achievements` | `on`, `quiet`, `off` | `"on"` | honoured: achievements ([ACHIEVEMENTS.md](ACHIEVEMENTS.md)) unlocked with a pop-up, unlocked silently, or not tracked. Unlocks go to `<save folder>/achievements-<game>.json` |
| `autosave` | bool | true | the game's own save state on a new map, every 5 minutes and on quit, see [Autosave](#autosave) |
| `language` | string | `"ja"` | **reserved**: stored only, no effect yet |

### input

`keyboard` and `gamepad` map an **action** to a list of key/button names; several names per action are
fine and an empty list unbinds it. Actions (PS1 digital pad): `up down left right cross circle square
triangle start select l1 r1 l2 r2`. Names use SDL spelling: keyboard `SDL_GetScancodeName`
(`"Return"`, `"Space"`, `"Right Shift"`, `"F"`), gamepad `SDL_GetGamepadStringForButton/Axis` (`"a"`, `"b"`,
`"x"`, `"y"` = south/east/west/north, `"dpup"`, `"start"`, `"back"`, `"leftshoulder"`, `"lefttrigger"`...).
An action present in the file replaces that action's defaults; absent actions keep them. Unknown actions
and unknown key names log a warning and are ignored. Defaults: see `KeyboardMap()` / `GamepadMap()` in
`src/host/host_logic.cpp`.

`hotkeys` maps every in-game **host action** to one key chord (SDL scancode names as in `keyboard`, optionally
prefixed by `Ctrl+`, `Shift+`, `Alt+` or `Gui+`: `"Ctrl+S"`, `"Alt+Return"`): see [Hotkeys](#hotkeys).
`gamepad_hotkeys` binds the same actions to a gamepad button held together with the **hotkey button**.
Unknown actions, bad chords and unknown button names log a warning and keep the default.

`glyphs` (CLI `--glyphs`, launcher Settings > Controls "Button icons"): the games' PS1 button icons (the
triangle of the item menu, L1 / R1 of the battle Analyze screen) drawn as the buttons of your controller.
`auto` (default) follows the first connected gamepad (Xbox, PlayStation or Switch pads; a keyboard, no gamepad
or another kind keeps the original icons), `playstation`, `xbox`, `nintendo` force a layout, `off` keeps the
original icons. Each icon shows the button mapped to that PS1 button in `gamepad`, so a remap moves the glyph
too. See [docs/CONTROLLER_GLYPHS.md](CONTROLLER_GLYPHS.md).

`vibration` (in-game menu Settings > Controller, launcher Settings > Controls "Vibration"): strength of the
controller vibration, 0-100 percent, default 50; 0 turns it off. Both games drive the DualShock motors and have
their own switch, Config > Vibration (on by default), which still applies. The motors stop on pause, focus loss,
the in-game menu, fast-forward, a controller unplugged and quit.

How it works (`src/input/ps1_pad.h`): the emulated pad is a DualShock left in digital mode (ID `41h`, two button
bytes, as before). At boot both games enter its config mode (`43h`), read its description (`45h`, `46h`, `47h`,
`4Ch`) and map the motors (`4Dh 00 01 FF FF FF FF`); after that the first byte of each `42h` poll drives the small
motor (on/off) and the second the large one (0-255). Seen in traces (US *Eternal
Punishment* disc, translated *Innocent Sin* image): EP pulses the large motor during attacks in battle (event
battle 1, started with `--warp-battle 1`; none from boot to the first field); IS drives both motors in the opening
scene (frames 5045-6430 of `docs/examples/is_new_game_to_field.txt`) and sends nothing there with "VIBRATION OFF"
chosen on its title menu. EP's switch is in the main menu, Config > Vibration; IS also shows it on the title menu.
A save state made by an older build holds a game that found no
DualShock: it does not vibrate after loading such a state, only after starting the game again.

### game

One object per game, keyed by the disc serial the engine recognises (e.g. `SLPS-02785`, or `SLPS-02100` for
*Innocent Sin*). Disc images are `.cue`/`.bin`, `.iso` or `.chd` (MAME compressed CD, read with libchdr) everywhere a
disc is given (`personarm_sdl`, `personarm --boot`, `personarm_native`, the launcher). Unset keys
(or `""`) mean "not set". The section is chosen after the disc boots.

| key | meaning | CLI equivalent |
|---|---|---|
| `memcard1`, `memcard2` | raw `.mcd` path per slot | `--memcard1/2` |
| `text_speed` | `normal`, `fast` (the game's own accelerated reveal, as with a button held: about 4x on EP, text pauses skipped), `instant` (a whole page at once) | `--text-speed` |
| `encounter_rate` | `normal` (default), `reduced` (about half the random battles), `none` (no random battles; scripted and boss battles still happen) | `--encounters` |
| `skip_fmv` | `true`: every movie ends on its first frame (the game's own skip exit), the intro and the new-game opening included | `--skip-fmv` |
| `battle_speed` | `1` (default), `2`, `3`: emulated frames per 1/60 s while a battle is on screen (scene mode word `& 0xFF == 2`: JP `0x8007E298`, US `0x8007F9B8`; *Innocent Sin* Rev 1 `0x80079A18`, translated `0x8007CAE8`). One picture in N, as fast-forward; the battle's sound plays N times faster at its own pitch; the field runs at normal speed and the battle itself is the same. Capped by how fast the PC emulates | `--battle-speed` |
| `fast_loading` | `true`: CD data reads run 8x faster (sectors and the drive's pause), so maps, battles and menus load sooner; movies, XA voice and music (read in XA or CD-DA mode) keep the real speed, and the drive still waits for the game to take each sector. Default `false` (the real 2x drive). Any disc; not part of save states. Loads end about 0.75-2.6 s sooner, not 8x: the games' fades and own pacing stay ([STEP5_PROFILE.md](STEP5_PROFILE.md#result-fast-loading)) | `--fast-loading` |
| `mods` | mods directory | `--mods` |
| `recomp` | native (recompiled) code, default `true`: the modules `personarm_native` built from this disc on this PC (docs/NATIVE_CODE.md), or those linked into a developer build. None yet or stale: the interpreter runs, with a `[native]` line on stdout | `--recomp`, `--no-recomp` |

Gameplay options (`text_speed`, `encounter_rate`, `skip_fmv`, `battle_speed`) exist for disc 1 of `SLPS-02785` (JP) and
`SLUS-01158` (US), and for *Innocent Sin* (`SLPS-02100`) on its two known images, the Redump "(Japan) (Rev 1)" and the
fan-translated one ([INNOCENT_SIN.md](INNOCENT_SIN.md#gameplay-options)). The patches are chosen by disc image (serial and
boot EXE hash, as in save states); the settings stay under `game.SLPS-02100` for both images. On another disc or image,
or when the game's code is not the expected one, the option is skipped with a line on stderr (`[GAMEPLAY] ... no patch for disc ...` or `[PATCH] ... skipped`) and
the game runs untouched. Left at their defaults they change nothing. `encounter_rate` and `skip_fmv` rewrite a few
instructions of the field / movie code each time it is loaded: with `recomp` that code then runs interpreted. A
message window keeps the reveal delay it was opened with (or its own, on EP), so `text_speed` also sets a flag on each
open window every frame (window +0x18: `0x20` accelerated, `0x40` whole page; window table at `0x8007CEA0` EP JP,
`0x8007E5C0` EP US, `0x80078610` Innocent Sin Rev 1, `0x8007B6E0` translated).

## Hotkeys

Every host action is rebindable, on the keyboard (`input.hotkeys`) and on a gamepad (`input.gamepad_hotkeys`).
The launcher's game page has a **Controls / Hotkeys** section for it (click a field and press the key or combo;
a dropdown for the gamepad button; conflicts swap, game keys are refused on their own).

| action | keyboard default | gamepad default (hotkey button + ...) |
|---|---|---|
| `save_state` | F5 | R1 (`rightshoulder`) |
| `load_state` | F8 | L1 (`leftshoulder`) |
| `prev_slot` / `next_slot` | F6 / F7 | D-pad left / right (`dpleft` / `dpright`) |
| `fast_forward` (held) | Tab | R2 (`righttrigger`) |
| `encounter_rate` | F1 | Triangle (`y`) |
| `battle_speed` | F2 | Square (`x`) |
| `skip_fmv` | F3 | Circle (`b`) |
| `text_speed` | F4 | Cross (`a`) |
| `toggle_fullscreen` | Alt+Return | none |
| `quit` (opens the in-game menu, whose Quit quits) | Escape | none |

- **Keyboard chords**: `"Ctrl+S"` works on keyboards without an F-row. The modifiers must match exactly (a plain
  `F5` does not fire on Shift+F5). While a chord with a modifier is held, its key does not reach the game even when
  the game uses it (so `Ctrl+S` does not press Square).
- **Gamepad**: all 14 PS1 buttons belong to the game, so emulator actions need the **hotkey button**
  (`gamepad_hotkeys.modifier`, default `guide`, the PS / Xbox button where SDL reports it). Hold it and press the
  action's button. While the hotkey button is held, the buttons of every bound combo are not sent to the game, and a
  combo button pressed under the hotkey button stays hidden until released. Steam or the Xbox Game Bar can swallow
  the Guide button: set `modifier` to another button, e.g. `"touchpad"` (DualSense touchpad click, free) or `"back"`
  (Select; the game then also sees Select while you press it). Button names: `a b x y back guide start leftstick
  rightstick leftshoulder rightshoulder dpup dpdown dpleft dpright misc1 touchpad lefttrigger righttrigger` (SDL3
  names; `a b x y` are Cross, Circle, Square, Triangle). `""` unbinds an action. A bound button may not be the hotkey button.
- `gamepad_hotkeys.fast_forward_alone` (default `rightstick`, R3): fast-forward held on its own, no hotkey button;
  `""` turns it off.
- **Gameplay tricks** (F1-F4 by default): one key per option cycles it and writes it to this file under
  `game.<serial>` (only that key, onto the file as it is then, so launcher edits and unknown keys survive):
  `encounter_rate` normal, reduced, none; `battle_speed` 1, 2, 3; `skip_fmv` off, on; `text_speed` normal, fast, instant.
  The patches are rebuilt on the spot: if the code they rewrite is already loaded they take effect at once, otherwise
  the notice says `(applies from the next area)` (encounters) or `(applies from the next movie)` (skip movies). Going
  back to the original encounter / movie code restores it at once. Text speed back to `normal` restores the game's own
  delay when it was seen this session, else `(applies after restart)` (EP: windows open when you switch back keep
the faster pace until they close). A disc with no patch for the option logs
  `[GAMEPLAY] ... no patch for disc` and the notice says it is not supported.
- **On screen**: every action shows a toast at the bottom (2 s, fading) and on stderr / the window title, drawn before
  the present and never in screenshots or frame dumps. The gameplay tricks also show badges top-right (`video.show_status_icons`),
  and a slot change, save or load shows a `SLOT n` badge for 2 s.

## In-game menu

Esc (the `quit` hotkey) or the hotkey button tapped on its own opens a menu over a still copy of the last picture.
The game stands still and silent while it is open and gets no input; the key or button that closes it is held back
from the game until let go. It is drawn after any screenshot read, so it is never in `--screenshot`, `--dump-dir`
or a save state. Arrows, D-pad or left stick move; Enter, Space or A choose; left / right change a value; Esc,
Backspace, B, Guide or the right mouse button go back (from the first page: resume). The mouse hovers and clicks rows,
drags no sliders but clicks on their track, and the wheel scrolls. `MORE` in the footer means rows below.

- **Paused**: Resume, Reset (back to the game's first frame, from a state taken at boot), Fullscreen, the save-state
  slot with "Saved 3 min ago" / "Empty", Save state, Load state (the same files as F5 / F8), Load autosave (only when
  there is one, with its age), Settings, Back to the
  launcher (only when the launcher started the game) and Quit.
- **Settings**: Video (renderer, internal resolution, frame rate, VSync, widescreen, room edges, movies fill, movie
  quality, window mode), Gameplay (text speed, encounters, battle speed, skip movies, fast loading; for this disc),
  Sound (volume, mute), Controls and Controller (each pad input: choose it, press a key or button; Esc cancels;
  Default controls / Default controller), Interface (status icons, pause in the background, achievements, autosave).
- **Live**: window mode, everything in Gameplay, Sound and Interface, and the bindings. The rest of Video says
  "Applies after restart" once it differs from what this run started with.
- Every change is written at once to this file, only the keys changed and onto the file as it is then (the launcher
  shows them next time). A value given on the command line shows in the menu and is written only if changed there.
- "Back to the launcher" exits with 0; Quit exits with 3 when the launcher started the game (`PRM_LAUNCHER` set),
  so the launcher stays closed, else with 0.
- QA (hidden window): `PRM_MENU_AT=N[:settings/video]` opens it (and those pages) at frame N, once;
  `PRM_MENU_NAV=.ddo` feeds one move a frame (`u d l r o b`, `.` none); with `PRM_WINDOW_SHOT=file.bmp` the window
  is saved once the moves are done, then the run ends.

The menu is shared with the 3DS runtime (`src/ui/ingame_menu.h`, docs/CTR_IO.md): ink black panel, red slanted
title, condensed caps headings, square corners, no animation; text is SDL's 8x8 font at a whole multiple of the
window height (x2 at 720p, x3 at 1080p, x6 at 4K).

## Save states and fast-forward

Default keys in `personarm_sdl` (rebindable, see [Hotkeys](#hotkeys); gamepad: hotkey button + R1 / L1 / D-pad / R2):

| key | action |
|---|---|
| F5 | save the whole machine to the current slot |
| F8 | load the current slot |
| F6 / F7 | previous / next slot (0-9, starts at 0) |
| Tab (held), gamepad right-stick click (held) | fast-forward |

- **Files**: `<save_dir>/<serial>.state<N>` (e.g. `SLPS-02785.state0`); with an empty `save_dir`, the
  settings directory. Written atomically (`.tmp` then rename). The result shows as a toast
  (`Saved to slot 3`, `Loaded slot 3`, `Slot 4 (empty)`, `Slot 4 - saved 2 min ago`, or the reason a load failed), plus
  a `SLOT n` badge, on stderr (`[state] ...`) and in the window title for 3 s.
### Autosave

`general.autosave` (default on; in-game menu Settings > Interface, launcher Settings). `personarm_sdl` keeps one more
state, `<save_dir>/<serial>.autosave`, apart from the numbered slots and the memory cards:

- written when the game's field area changes (at most once every 60 s), after 5 minutes of play since the last
  autosave (Innocent Sin's dungeons keep one area; paused time does not count, and the count starts again after
  loading a state) and on quit from the menu or by closing the window. Only from the field, a dungeon or a battle (not the title screen, a movie or the scene after a lost battle), so starting and leaving does
  not replace it. A known disc only; loading a state or Reset is not an area change. Like F5, any frame.
- the machine is copied between two frames (a few ms) and written by another thread, through `.tmp` and a rename.
- **Load autosave** in the pause menu loads it as F8 loads a slot.
- the launcher's backups do not include it (it changes all the time; slots and cards are backed up as before).
- a `--hidden` run writes it only with `PRM_AUTOSAVE` set.

- **What a state holds**: CPU (registers, delay slots, COP0), GTE, RAM, scratchpad, GPU (VRAM, registers,
  packet and transfer state), DMA, interrupt controller, timers, CD-ROM (controller, position, pending
  responses, sector buffers), XA decoder, MDEC, SPU (sound RAM, voices, reverb, queued CD audio), the
  SIO0 pad/memory-card protocol position, the HLE kernel (open files, card handles, IRQ chain position;
  its tables live in RAM), lazy device time, gameplay-patch counters and which recompiled modules were
  live (re-checked against the loaded RAM by their code hash).
- **What it does not hold**: memory card images. A state never rewrites your `.mcd` saves: loading an
  old state keeps the cards as they are now (as on real hardware with a card swapped in).
- **Format**: binary, little-endian: `PRMSTATE`, u32 format version, disc serial, build id (version and
  git commit), u64 frame, then tagged sections. A state from another disc or another format version is
  refused with a message and the game keeps running untouched; so is a truncated file. A state from
  another build with the same format version loads (warning on stderr), so states survive updates.
  A state loads the same with or without `recomp`. Different mods or gameplay options than when it was saved:
  it loads, the current options stay active (warning on stderr).
- **Fast-forward**: while held, up to `video.fast_forward_max` emulated frames run per 1/60 s (less if the
  PC is slower), one picture in `fast_forward_max` is shown and the sound is dropped (no pitched or
  crackling audio). `--unthrottled` is already uncapped.
- **Scripted (headless)**: `personarm --boot <disc> ... --save-state-at <N> <file>` writes a state at the
  end of frame N; `--load-state <file>` starts from it and runs to `--max-frames`. With the same input
  script, the RAM and VRAM at the end are byte-identical to the uninterrupted run (checked on disc 1).

## Command line

Existing flags keep working and win over the file. New: `--settings F`, `--save-settings`,
`--window-mode M`, `--window-scale N`, `--volume N`, `--mute`, `--pgxp`, `--widescreen-edges E`, `--fmv-fill F`, `--fmv-quality Q`, `--texture-filter M`, `--true-color`.

### Recording your play: `--record-input <file>`

`personarm_sdl <disc.cue> --record-input session.txt` writes the pad presses of the session as an
`--input-script` file (`<frame> <button> <hold>` per line; several buttons may start on the same frame).
The header comment has the disc serial, the date and the memory cards used. The file is rewritten every
600 emulated frames and on quit, so a crash loses at most 10 s. Frames spent paused (`pause_on_focus_loss`)
do not count. It also records the presses of a `--input-script` given at the same time (the effective pad).
Replay with `personarm --boot <disc.cue> --input-script session.txt --max-frames N` (N is in the header).
Replay is exact only from the same starting state: same disc, same memory card contents, no mods.
Recordings can contain your saves' effects: do not commit them.

## Shin Megami Tensei IV (Native engine)

SMT IV's settings live in the title's `settings.toml` (the launcher's game page writes it; both engines read it), not
in this file. Native's renderer keys, also on `personarm_ctr run`'s command line:

| Key | Values | Default | Notes |
|-----|--------|---------|-------|
| `native_renderer` | `gpu`, `software` | `gpu` | same as `--renderer`. `gpu` draws the 3DS GPU's work on the host GPU (SDL_gpu; D3D12 on Windows, Vulkan elsewhere); where no device can be made the software renderer runs, with a line on stderr. Classic's own `renderer` key is not read. See [CTR_GPU.md](CTR_GPU.md) |
| `resolution` | 1..8 | 3 | same as `--resolution`; the launcher's Internal resolution. Times the console's resolution the GPU renderer draws at; the software renderer draws at 1x. Frame dumps are at the console's resolution either way |
| `movie_filter` | `sharp`, `smooth`, `off` | `sharp` | same as `--movie-filter`; the launcher's Movies. How the GPU renderer enlarges the movies (y2r:u's pictures) to the internal resolution: Catmull-Rom, bilinear, or the game's own nearest sampling (square pixels). Drawing only. See [CTR_GPU.md](CTR_GPU.md), "Movies" |

The free camera (USA release; the launcher's Camera section and the pause menu's Settings > Camera), in the
`[native]` table, read by Native only. While walking, the right stick turns and tilts the camera, and so does the
mouse while its right button is held:

| Key | Values | Default | Notes |
|-----|--------|---------|-------|
| `free_camera` | `true`, `false` | `true` | off: the right stick only moves the touch cursor and nothing is changed in the game. On by default because nothing changes either until the stick or the mouse is used |
| `camera_stick` | 25..300 | 100 | stick speed in %; 100 turns 165 degrees a second at full deflection (the console's L and R: about 90) |
| `camera_mouse` | 25..300 | 100 | mouse speed in %; 100 is 3,000 counts for a whole turn |
| `camera_invert_y` | `true`, `false` | `false` | up and down swapped, stick and mouse |
| `cursor_pad` | a controller button | `LeftTrigger2` | held while walking, the right stick moves the touch cursor instead of the camera (`touch_pad`, R3, touches there). In menus and battles the stick is always the cursor's |

The Single layout (`layout = "single"`, Native only; the launcher's Screens and the pause menu's Settings > Screens):
the top screen fills the window and the bottom one shows over it, in a corner, until you hide it. In the `[native]` table:

| Key | Values | Default | Notes |
|-----|--------|---------|-------|
| `overlay_key`, `overlay_pad` | a key code, a controller button | `KeyT`, `LeftThumb` | shows and hides the bottom screen; it also shows by itself while the touch cursor is used |
| `overlay_size` | `small`, `medium`, `large` | `medium` | a third, a half or two thirds of the top screen's height |
| `overlay_corner` | `bottom_right`, `bottom_left`, `top_right`, `top_left` | `bottom_right` | the corner of the window |

`autosave` (`true`, the default, or `false`; the `[native]` table, the pause menu's Settings > Autosave and the
launcher's SMT IV pages): Native's autosave on a new map, every 5 minutes and on quit, in SMT IV USA and Japan and
Apocalypse USA
(docs/CTR_RUNTIME.md, "Autosave").

Save states and Reset on Native (docs/CTR_RUNTIME.md, "Save states and Reset"): F5 saves the whole machine to the
current slot, F8 loads it, F6 / F7 pick slot 1-4 (fixed keys, not in the `[keys]` table), and the pause menu has
Reset and the same slots. Files go to `<save dir>/states/slotN.state`, the save dir being `--save-dir`, else
`<data>/user` (where the launcher keeps the game's saves). A state of another game or another version of it, or one
made by another version of PersonaRM, is refused with a message. Headless: `--save-state N <file>`, `--load-state
<file>`.
