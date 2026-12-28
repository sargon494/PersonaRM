# 3DS runtime: input and save data

Milestone 5, first part, of docs/CTR_RUNTIME.md: `hid:USER` reports the player's input and `fs:USER` keeps save
data on disk. Code: `src/ctr/runtime/hid.cpp`, `src/ctr/runtime/fs.cpp` (out of `services.cpp`), the input
sources in `tools/personarm_ctr/` (`main.cpp`, `sdl_input.cpp`). Behaviour follows Zakuro (MIT, see
`THIRD_PARTY_NOTICES.md`), layouts and commands from 3dbrew.org.

## Running

```
personarm_ctr run <image> --native <library> --mute [--frames N] [--trace <file>]
                  [--input-script <file>] [--save-dir <dir> | --data <dir>] [--window [--scale N]]
```

- **Window**: `--window` shows both screens until it is closed (the window's close button, or the pause menu's Quit or Back to the launcher); `--scale N` (1-8, default 2) sizes it at
  N times 400x480. The launcher's Native engine passes both (docs/LAUNCHER.md).

- **Saves** go to `--save-dir`, else `<--data>/user`, else `./user`. The launcher passes Zakuro
  `--data <data>/ctr/<title>/data`, and Zakuro keeps saves in `<that>/user`: the same folder, so when the launcher
  switches to our runtime with the same `--data`, a save made on Zakuro continues. `--mute` is accepted (nothing is
  played yet).
- **Input script** (headless tests): one press per line, `#` starts a comment.

  ```
  # frame  what              [frames held, default 5]
  400      START
  460      A+B               10
  500      touch 160 120     3     # bottom screen pixel, 0-319 x 0-239
  520      circle 0 1        30    # circle pad, -1..1 per axis, up and right positive
  ```

  Buttons: `A B X Y L R START SELECT UP DOWN LEFT RIGHT`. Presses that overlap are merged.
- **Touch** in the window: the left mouse button on the bottom screen.
- `--fast-until N` skips drawing (and the transfers to the screens) until frame N, to reach a late scene quickly.
- **Keyboard and gamepads** (built with `-DPRM_WITH_SDL3=ON`), added on top of the script. Gamepads work without a
  window; the keyboard once the window has focus. The bindings are the player's, from `<data>/../zakuro/settings.toml`'s
  `[keys]` and `[pad]` tables, which the launcher's Controls section writes for both engines (docs/LAUNCHER.md) in the
  names Classic reads: keys as keyboard codes (`KeyW`, `ArrowUp`, `Enter`, `ShiftLeft`; `KeyScancode` in
  `src/ctr/settings.cpp` turns them into SDL scancodes), buttons by their place (`South`, `East`, `LeftTrigger` = the
  shoulder, `LeftTrigger2` = the trigger, `Select`, `DPadUp`; `SdlPadButton` in `sdl_input.cpp`). Inputs the file
  leaves out keep the defaults (`kCtrInputs`, the launcher's `CTR_INPUTS`):

  | 3DS (`[keys]` / `[pad]` name) | keyboard | gamepad |
  |---|---|---|
  | A / B / X / Y (`a` `b` `x` `y`) | L / K / I / J | South / East / West / North (Xbox A / B / X / Y) |
  | L / R (`l` `r`) | Q / E | LeftTrigger / RightTrigger (the shoulders) |
  | START / SELECT (`start` `select`) | Enter / Backspace | Start / Select |
  | D-pad (`up` `down` `left` `right`) | arrow keys | DPadUp / DPadDown / DPadLeft / DPadRight |
  | Circle pad (`circle_up` ...) | W / S / A / D | left stick (dead zone 0.15) |

- **Pause menu** (`pause_menu.cpp`, `menu_pages.cpp`, with `--window`): Esc, the gamepad's Guide, or Start and Select
  held together open the in-game menu both hosts share (docs/SETTINGS.md, "In-game menu", for the keys, mouse and
  look). Paused: Resume, Reset (back to the moment before the first frame), Fullscreen, Save states (Slot 1-4 with
  "Saved N min ago" or "Empty", Save state, Load state; docs/CTR_RUNTIME.md, "Save states and Reset"), Settings, Back
  to the launcher (when the launcher started the game) and Quit. Settings: Screens (layout, with Single the bottom screen's size and corner, window size,
  and for SMT IV Widescreen, "Applies after restart"), Sound (volume, mute), Enhancements (SMT IV: EXP and Macca
  multipliers, Easy recruit), Controls and Controller (the bindings above: choose one, press a key or button; Esc
  cancels; the defaults). Layout, window size, sound, bindings and enhancements apply at once; an enhancement turned
  off has its control byte cleared. Each change is saved to `settings.toml` (the player's other lines kept; F9 / F10
  layouts still last only until the run ends) and to the cheat file, and the launcher reads both back after the run.
  While it is open the game does not run, its sound is silenced and it gets no keyboard, gamepad or touch input; the
  key or button that closes it is held back until let go. It is drawn over the screens at the window's own pixels,
  never into the game's picture or a frame dump. Quit exits with 3 when the launcher started the game (the launcher
  stays closed). Other keys: F5 save state, F8 load state, F6 / F7 previous / next slot (the window's title says
  what happened for a few seconds), F9 / F10 layouts, F11 or Alt+Enter fullscreen.

## hid:USER

The shared block (0x2B0 bytes) is written once a frame, before the frame runs, from `Runtime::hid_input`:

| Offset | Section | Ring |
|---|---|---|
| 0x000 | pad: header, held buttons at 0x1C, entries at 0x28 (held, pressed, released, circle pad x/y as +-150) | 8 x 0x10 |
| 0x0A8 | touch screen: header, entries at 0x20 (x, y, touched) | 8 x 8 |
| 0x108 | accelerometer: header, raw sample at 0x18, entries at 0x20 (x, y, z) | 8 x 6 |
| 0x158 | gyroscope: the same | 32 x 6 |

Each header holds the ticks of the ring's last two restarts and the index just written. The circle pad's direction
bits (28-31) are set from its axes past half way. The motion sensors report only while a title has them on
(Enable/DisableAccelerometer 0x11/0x12, Enable/DisableGyroscopeLow 0x13/0x14), as a console held upright and still:
the accelerometer reads one g (-512) down its y axis, the gyroscope nothing. The pad and touch events are signalled
every frame, a sensor's while on. Also: GetIPCHandles 0x0A, GetGyroscopeLowRawToDpsCoefficient 0x15 (14.375),
GetGyroscopeLowCalibrateParam 0x16, GetSoundVolume 0x17.

## fs:USER

Archives: the RomFS of the image (OpenFileDirectly on SelfNCCH), the system's bad word list (built in memory), and
the writable ones, each a folder under the save folder:

| Archive | Folder |
|---|---|
| save data 0x4 | `savedata/<title id, 16 hex digits>/` |
| extra data 0x6 | `extdata/<id>/` |
| shared extra data 0x7 | `extdata/shared/<id>/` (the play coins, `00000000F000000B/gamecoin.dat`, made on first open) |
| SD card 0x9 | `sdmc/` |

Next to each archive's folder, `<folder>.format` keeps how it was formatted (total size, directories, files, duplicate
data: four little-endian words), what GetFormatInfo answers; a folder that does not exist is an archive never formatted
("not formatted", or for extra data "not found"). Guest paths may not leave their archive (`..` or `:` is refused).

Commands: Initialize 0x0801/0x0861, OpenFile 0x0802, OpenFileDirectly 0x0803, DeleteFile 0x0804, RenameFile 0x0805,
DeleteDirectory(Recursively) 0x0806/0x0807, CreateFile 0x0808, CreateDirectory 0x0809, RenameDirectory 0x080A,
OpenDirectory 0x080B, OpenArchive 0x080C, ControlArchive 0x080D (the commit), CloseArchive 0x080E,
FormatThisUserSaveData 0x080F, FormatSaveData 0x084C, GetFreeBytes 0x0812, IsSdmcDetected/Writable 0x0817/0x0818,
CheckAuthorityToAccessExtSaveData 0x083D, GetFormatInfo 0x0845, Create/DeleteExtSaveData 0x0851/0x0852, Set/GetPriority
0x0862/0x0863, Set/GetThisSaveDataSecureValue 0x086E/0x086F. Files: Read, Write, GetSize, SetSize, GetAttributes,
SetAttributes, Close, Flush, SetPriority, GetPriority, OpenLinkFile. Directories: Read, Close.

Writes go to the host file at once, as on Zakuro; the commit has nothing left to do. A crash in the middle of a save
can leave it half written (the console's duplicate-data saves would not); marked `shortcut:` in `fs.cpp`.

**A Citra/Azahar save** (from their source's layout, not tried with a save they wrote): a cartridge title's save there is the folder
`sdmc/Nintendo 3DS/<id0>/<id1>/title/00040000/000e5c00/data/00000001/` with its files, and its format next to it in
`00000001.metadata`, the same four words. The launcher imports it (docs/LAUNCHER.md, "Import a save"):
the files into `savedata/00040000000E5C00/`, and the four words, always the same, as `savedata/00040000000E5C00.format`.

## What SMT IV does (USA, the hinted library, 4,200 frames)

Without input, 600 frames run as before; at start-up the title opens the play coins (OpenArchive 0x7, CreateFile
answered "already exists", later OpenFile and Read/Write of `gamecoin.dat`) and asks for its save data (OpenArchive
0x4: "not formatted").

With an input script pressing START, then A 60 frames later, every 120 frames from frame 400 (`--input-script`),
all 4,200 frames run: past the title screen the game formats its save data (FormatSaveData 0x084C: 512 blocks of 512
bytes, 6 files, no duplicate data), opens it, checks the SD card (0x0817) and its DLC (`am:app` 0x1007 and 0x1005: none
installed, answered in `services.cpp`), then looks for `/sdds4game1.sav` and `/sdds4game2.sav` (not there: a new
player). Zakuro, given the same presses (its `ZAKURO_REPLAY`, windowed, `RUST_LOG=zakuro_core=trace`), makes the same
file calls in the same order with the same results (compared from both logs) and writes the same `.format`;
`scripts/ctr-trace-diff.sh` puts each thread's first difference where milestone 1 had it (timing, the silent DSP),
before any input. Writing a save needs a new game
played through its opening, which needs the screen (the GPU part).
