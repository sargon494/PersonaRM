<div align="center">

<img src="site/assets/logo-480.png" alt="PersonaRM" width="360" />

# PersonaRM

**A native PC runtime and launcher for *Persona 2* (PlayStation 1) and *Shin Megami Tensei IV* (Nintendo 3DS, in progress)**

[![License: GPL v3+](https://img.shields.io/badge/License-GPL%20v3%2B-d7172a.svg)](./LICENSE)
[![Platform: Windows | Linux](https://img.shields.io/badge/Platform-Windows%20%7C%20Linux-lightgrey.svg)](#building-from-source)
[![Language: C++17](https://img.shields.io/badge/C%2B%2B-17-00599C.svg)](#building-from-source)
[![CI](https://github.com/sargon494/PersonaRM/actions/workflows/ci.yml/badge.svg)](https://github.com/sargon494/PersonaRM/actions)
[![Project site](https://img.shields.io/badge/Website-GitHub%20Pages-6e0b14.svg)](https://sargon494.github.io/PersonaRM/)

[Website](https://sargon494.github.io/PersonaRM/) · [Status](#status) · [Roadmap](#roadmap) · [Quick start](#quick-start) · [Building](#building-from-source) · [Documentation](#documentation) · [Contributing](#contributing)

<a href="https://sargon494.github.io/PersonaRM/#film"><img src="site/assets/launcher-film.jpg" alt="The PersonaRM launcher: a library of four games" width="720" /></a>

[▶ Watch the launcher in 30 seconds](https://sargon494.github.io/PersonaRM/#film)

</div>

---

## Overview

PersonaRM runs *Persona 2: Eternal Punishment* and *Persona 2: Innocent Sin* (Japan) natively on Windows and Linux, without an external emulator. It rebuilds the PlayStation 1 hardware the game depends on (MIPS R3000A CPU, GTE, GPU, MDEC, SPU, CD-ROM) and wraps it in a launcher that manages your disc images, controls, and display options.

> **Not fully playable yet.** PersonaRM is a research-driven work in progress, and the first public builds are on [GitHub Releases](https://github.com/sargon494/PersonaRM/releases) (v0.5.0 is the latest). Both games boot with native code, and automated checks visit every area and event battle; neither has been played start to finish yet, so expect bugs and report them on [GitHub Issues](https://github.com/sargon494/PersonaRM/issues). An optional SDL3 window shows it live, with music and sound effects from the emulated SPU. See [Status](#status) for what exists today.
>
> **Current phase: Shin Megami Tensei IV (Nintendo 3DS), in progress.** Both Persona 2 games are complete (Eternal Punishment in v0.3.0, Innocent Sin in v0.3.7). SMT IV (Nintendo 3DS, USA) is included from v0.4.0 as an early preview, improved in v0.4.1: the launcher lists it, prepares Native from the player's own decrypted image, and can run it on the Classic engine or on PersonaRM's own Native engine, which now draws on the graphics card (in progress: reaches the story's opening, Tokyo, the capital and the first battles, and in the developer's tests the Black Samurai chapter). Save states, Reset and remappable controls are available, and HD texture packs in the standard 3DS pack format work on Native's GPU renderer. SMT IV Japan and SMT IV: Apocalypse (USA and Europe) join as early previews on the Native engine in v0.4.2, and Apocalypse can import an SMT IV save from the SD card. In v0.4.3, SMT IV (USA 1.0, Native engine) gets a free camera, controller touch and fast-forward. Since v0.5.0, the Classic engine compiles the game's code in memory as it starts: there is no preparation step, and it runs about three times faster. Normal saves carry over, but save states (F5) made with the older Classic do not load. Next: playing SMT IV further. Details: [docs/CTR_ROADMAP.md](docs/CTR_ROADMAP.md).
PersonaRM follows a strict **Bring Your Own Copy (BYOC)** model:

- **No game content is distributed.** The repository contains no game binaries, ROMs, or assets.
- **You supply your own disc.** Provide an image (`.cue`/`.bin`, `.iso`, `.img`, or `.chd`) from a copy you own.
- **Quality of life.** Save states (F5 save, F8 load, ten slots) and hold-to-fast-forward up to 16× are in the window build ([settings](docs/SETTINGS.md#save-states-and-fast-forward)). Every shortcut can be rebound in the launcher's Controls / Hotkeys section, including key combos such as Ctrl+S ([hotkeys](docs/SETTINGS.md#hotkeys)). On a gamepad, hold the hotkey button (Guide/PS by default, or touchpad/Select) with R1 to save, L1 to load, D-pad left/right to change slot, R2 to fast-forward, and a face button for each of the four gameplay tricks.
- **Planned enhancements.** Widescreen is experimental (`--widescreen 16:9` or `21:9`). The games' button icons are drawn as PlayStation, Xbox or Nintendo controller buttons (`input.glyphs`, [docs/CONTROLLER_GLYPHS.md](docs/CONTROLLER_GLYPHS.md)).

New to the codebase? Start with the [Developer Guide](docs/DEVELOPER_GUIDE.md) and the [Architecture overview](ARCHITECTURE.md).

## What we know about the game

Verified by reading the Japanese release's discs and executable (nothing here is copied from the game):

- The main game is one disc. The Japanese *Deluxe Pack* adds a separate **Sumaru TV Special Preview Disc**, which boots on its own with its own executable and is not a second story disc.
- Both discs use the standard `PS-X EXE` format and share one engine, built with the Sony PsyQ libraries.
- Game data lives in numbered `F*.BIN` / `F*.EXT` containers indexed by a position table on the disc. Many containers are RLE-compressed. Videos are 320×240 STR streams with XA audio.
- The game calls both BIOS routines and PlayStation hardware registers directly, so a faithful runtime needs both a BIOS layer and real hardware behaviour.
- Large parts of the game code are **overlays**: raw MIPS code loaded from the disc into fixed memory slots on demand. This shapes the design below.

## Roadmap

The chosen approach is an **interpreter-first native runtime**, with static recompilation added on top once the interpreter can be checked against a reference emulator.

### Core (shared by every PS1 game)

1. ✅ **CPU correctness.** A conformance test suite for every MIPS-I instruction, including delay slots, load delays, unaligned access, overflow traps, exceptions, and edge cases of `DIV`.
2. ✅ **Complete machine core.** Interrupt controller, DMA, timers, CD-ROM, joypad bus, and a real GPU rasterizer.
3. ✅ **First boot.** Disc 1 runs from the intro FMVs to player control and matches a reference emulator trace (gate G1). Eternal Punishment phase complete in v0.3.0.
4. ✅ **Static recompilation.** The main executable and each overlay are translated ahead of time, with the interpreter as fallback. Delivered in v0.2.0: the launcher prepares native code from your disc on first PLAY (TinyCC, cached), and it matches the interpreter.
5. 🔲 **Replace library routines** (video playback, pad, memory card, CD, SPU, GPU) with hand-written native code. Not started: today the game's own Sony PsyQ library code runs (recompiled) against emulated hardware registers, which is exact but not free. Each routine is replaced only where it pays off (speed, input latency, loading, enhancements) and only once a check shows identical game behaviour. See ADR-005 in [docs/research/ARCHITECTURE_DECISIONS.md](docs/research/ARCHITECTURE_DECISIONS.md).
6. 🟡 **Host layer.** Done: SDL3 window and input, host audio, the GPU renderer on SDL_gpu (D3D12 on Windows, Vulkan on Linux) in place of the planned OpenGL display, the launcher, and the first modern enhancements (internal resolution, frame interpolation, widescreen, save states, fast-forward, mods, gameplay options, controller glyphs). Left: widescreen polish (empty room edges at the sides). The GPU renderer no longer falls back to software; only 24bpp movies skip it (decoded at 1x, then upscaled on the CPU).

A JIT is not planned: the PS1 workload does not call for one.

### Games

- ✅ **Persona 2: Eternal Punishment** (JP primary, US supported). Phase complete in v0.3.0; fixes now come from player reports on GitHub Issues.
- ✅ **Persona 2: Innocent Sin** (Japan, Rev 1 and a fan-translated image). Boots, changes maps, fights all event battles and saves; gameplay options and 16:9 since v0.3.2. Done in v0.3.7: its first dungeon (Seven Sisters High) and its boss (Hanya) played through to the open city map with no crash, and a full 16:9 sweep (397 areas, 60 event battles, 40 dungeons, random battles and 20 movies) with no crash or hang. Known issues still open: possible jitter of fast particles at 120 Hz in a few dungeons, small translucent pieces in a few battles, and text columns with the GPU renderer at 4x in 16:9. 16:9 is still experimental; 4:3 is recommended.

### Next, in order

1. ✅ **Innocent Sin phase complete** (the items above), done in v0.3.7 and released as a patch version.
2. **Step 5, first routines:** CD (faster loading), pad (lower input latency) and video playback, each checked against the current code before it replaces it. Profiled first ([docs/STEP5_PROFILE.md](docs/STEP5_PROFILE.md)); the first result, a fast-loading option (off by default), is in: about 3x less CD reading, map changes about 0.8 s and battle entries about 2 s shorter. Input latency was measured too ([docs/STEP5_PROFILE.md](docs/STEP5_PROFILE.md)), and nothing on the port's side was worth changing; most of the delay is the games' own.
3. **Host layer polish:** done in v0.3.3, a basic PGXP-style precision option (no depth buffer or near-plane clipping yet). It keeps the sub-pixel vertex positions the GTE computes, so the scenery no longer wobbles when the camera moves in depth (the original PS1 rounds them to whole pixels). It is for the GPU renderer at 2x or more (since v0.4.2 also the software renderer at 2x to 4x), off by default. Done in v0.3.5: frame pacing at the display's refresh rate (for example 144 Hz) with vsync, the exact SPU interpolation table, steadier widescreen text and compass, and controller glyphs. Done in v0.3.6: enhanced movies (`video.fmv_quality`), a display-only smoother picture for the movies, soft widescreen edges and steadier movies.
4. **Multi-game launcher:** a game library (grid of games, a page per game) that stays light, ready for games from other consoles. v1.0 is kept for this launcher, not for a single game.
5. 🔨 **Shin Megami Tensei IV (Nintendo 3DS), in progress, early preview since v0.4.0 (improved in v0.4.1, free camera in v0.4.3, faster Classic engine in v0.5.0):** the launcher lists it, prepares Native from the player's own image, and runs it on the Classic or Native engine (in progress: reaches the story's opening, Tokyo, the capital and the first battles, and in the developer's tests the Black Samurai chapter). Japan and Apocalypse are early previews since v0.4.2. Next: playing SMT IV further. See [docs/CTR_ROADMAP.md](docs/CTR_ROADMAP.md).

**Future games** (planned, no dates, nothing playable yet): the launcher is meant to host more Atlus games. Wish list: Digital Devil Saga 1 & 2 (PlayStation 2). Each needs its own new console core, so these are long-term.

## Status

| Subsystem | Status |
|---|---|
| Disc reading (ISO 9660 and raw 2352-byte images, `.cue` resolution, `.chd`) | ✅ Implemented; `.chd` disc images work in the game and the launcher |
| `PS-X EXE` loader | ✅ Implemented (ELF is not supported) |
| MIPS-I CPU interpreter | ✅ Instructions, delay slots, exceptions and interrupts pass a 199-check conformance suite |
| Static analysis tools (`psx_analyze`: FILEPOS, file extraction, chunks, RLE, hazard scan, control-flow graph) | ✅ Implemented |
| GTE (geometry engine) | ✅ All 22 commands, FLAG and UNR division (not yet checked against real-hardware results) |
| GPU and VRAM | ✅ Software rasterizer: polygons, lines, sprites, textures with CLUT, semi-transparency, GPUREAD |
| MDEC video and XA audio | ✅ Wired in; the game's FMVs decode with sound (timing values approximated). Movies are shown enhanced by default (`video.fmv_quality`, launcher "Movie quality"): a display-only float decode with smooth colour, weaker 8x8 block edges and a sharper upscale; the game, VRAM and save states are unchanged, `original` shows the PS1 picture. See [docs/MOVIES.md](docs/MOVIES.md) |
| SPU audio | 🟡 Registers, ADPCM, pitch, ADSR and reverb on emulated time (44,100 Hz); CD/XA audio mixed in; music and sound effects play. Gaussian interpolation uses the exact hardware table (psx-spx) |
| BIOS HLE | ✅ Kernel events, interrupt chain, patchable tables and file calls the game uses and memory card calls |
| Interrupts, VBlank, root counters | ✅ Implemented (timing approximated) |
| DMA, CD-ROM | ✅ Wired into the bus; the game reads FILEPOS and its first overlay through them (timing approximated) |
| Real-game boot (`personarm --boot`) | 🔨 Disc 1: intro, title, new game, story scenes, free movement and the main menu (scripted input via `--input-script`); the menu cursor and UI labels on JP disc 1 are visible again (a GPU reset no longer wipes video memory); a first battle reached and won from a school save, with no emulator bugs on that path; disc 2 (Sumaru TV Special Preview Disc) boots and runs |
| Persona 2: Eternal Punishment, phase | ✅ Complete for this phase (v0.3.0). Automated checks visit every field area (0-323) on the JP and US discs in 4:3, 16:9 and GPU 4x at 120 Hz, and all 63 event battles plus the main menus, comparing native code with the interpreter and the GPU with the software renderer. Fixed: a one-frame floor flash in battles at 120 Hz, and a still object jumping at 120 Hz. F5 reports are still welcome |
| Persona 2: Innocent Sin (Japan, SLPS-02100) | ✅ Boots from power-on through the intro, title, new game and name entry to the first free movement, with sound, using native code. Tested with the original Japanese disc (Rev 1) and a fan-translated image. Shown in the launcher next to Eternal Punishment. Since v0.3.1, automated checks also change maps and start battles on all 397 areas and 60 event battles, on both the original Rev 1 and a fan-translated image, with native code matching the interpreter. Saving to and loading from the memory card works. The story was played by input script on the fan-translated image, with native code matching the interpreter, through Sumaru Prison, the Hirasaka shops, the first rumor and the Velvet Room into the first dungeon (Seven Sisters High) and its first random battle, about 53 minutes of play; saving there and continuing from the card works. In v0.3.7, its first dungeon and its boss (Hanya) were played through to the open city map with no crash, and a full 16:9 sweep (397 areas, 60 event battles, 40 dungeons, random battles and 20 movies) finished with no crash or hang; the original Rev 1 is played to the school's second floor. Since v0.3.3, in 16:9, characters no longer slide toward the centre during Persona summons in battle; the start-up compares with the PCSX-Redux reference emulator (Rev 1) like Eternal Punishment. Since v0.3.2, Innocent Sin has the same gameplay options as Eternal Punishment (text speed, encounter rate, skipping story movies with Start, and battle speed up to x3, limited by PC speed), set in the settings, with F1-F4 and on the launcher's Innocent Sin page. Its 16:9 widescreen is also fixed: the dungeon compass is centred in its ring, and battle dialogue boxes and portraits on later pages no longer stretch across the full width. Since v0.3.7, the 16:9 fixes from that sweep: characters no longer jump during Persona summons, the battle menu cursor stays on its menu, the help line and prompts are no longer stretched, and a darkness flash in one dungeon and one-frame glitches on slow frames are gone. |
| Reference comparison (gate G1) | ✅ Matches PCSX-Redux at event level up to the first overlay loads; known BIOS/timing differences |
| Trace format for reference comparison (`PRMTRACE v1`) | ✅ Format, comparator and `--trace-out` |
| Static recompiler (`tools/recomp_gen`) and native code | ✅ v0.2.0: the launcher prepares native code from your own disc on first PLAY (`personarm_native`, TinyCC bundled, about 10-15 s, cached); overlays covered (code-hash checked, interpreter fallback); on JP disc 1 the native and interpreter RAM match over 19,000 frames, about 2x faster. Settings toggle "Native code (recompiled)". Windows and Linux x64. See [docs/NATIVE_CODE.md](docs/NATIVE_CODE.md) |
| Memory cards / saves | ✅ Standard 128 KB `.mcd` cards via `--memcard1/2`; disc 1 saves and CONTINUE loads work. Since v0.3.1, saving to and loading from the memory card also works in Innocent Sin, memory cards are kept per disc image (the previous shared card is copied once, never deleted), and save states record their disc image |
| Shin Megami Tensei IV (Nintendo 3DS, USA) | 🔨 In progress; early preview since v0.4.0, improved in v0.4.1 (Classic and Native engines). Done: the cartridge reader, and preparation of the game on your PC for Native from your own decrypted `.3ds`/`.cci` image (about 15 seconds the first time, with nothing to install; Classic needs none since v0.5.0). The launcher lists the game and starts it, with screen settings, optional enhancements and a problem report. v0.4.1 adds GPU drawing on Native, save states, remappable controls and HD textures. v0.4.3 adds a free camera (USA 1.0, Native engine: the right stick, or the mouse with its right button held; B centres it), controller touch (hold L2/LT and move the right stick, R3 touches) and fast-forward with R2/RT or Tab. Unplugging a controller in use pauses the game. On Native, the first PLAY after updating from v0.4.2 or older prepares the game again, once. Since v0.5.0, Native has a Single screen layout: the top screen fills the window and the bottom one (the map and menus) sits in a corner; T or L3 shows or hides it, and its size and corner can be chosen. On Classic, Single screen shows a big top screen with the small bottom one beside it. Native also has two drawing fixes: a black box around a dying boss, and dots in the shop. Next: playing SMT IV further. See [docs/CTR_ROADMAP.md](docs/CTR_ROADMAP.md) |
| Shin Megami Tensei IV Japan and Shin Megami Tensei IV: Apocalypse (Nintendo 3DS) | 🔨 Early preview since v0.4.2, on the Native engine. Each is prepared from your own decrypted image, as the USA game is. Apocalypse can import an SMT IV save from the SD card (it reads the save, never writes it). The enhancements (widescreen, EXP, Macca, easy recruit) are for the USA SMT IV only. See [docs/CTR_ROADMAP.md](docs/CTR_ROADMAP.md) |
| Achievements (`data/achievements`, [docs/ACHIEVEMENTS.md](docs/ACHIEVEMENTS.md)) | 🟡 Persona 2: Eternal Punishment 13, Innocent Sin 15; Shin Megami Tensei IV 21, Apocalypse 3 (v0.4.3). Set to on, no pop-up or off, in the launcher and the in-game menu; a badge shows new unlocks |
| Mods: texture dump and replacement (`--texture-dump`, `--mods`) | 🟡 First version; texture mods are SDL3 window only, off by default. `--texture-dump <dir>` saves each texture uploaded to video memory as PNG (once per content hash); `--mods <dir>` draws replacement PNGs from `mods/<name>/textures/` (optional `manifest.json` priority). Output stays at native resolution; palette variants share one PNG; textures uploaded in pieces give one PNG per piece. Mods must contain only the modder's own images, never original game files. File mods (`files/Fnnnn.BIN`): a mod can replace a whole disc file, and the running game loads it instead of the disc copy; the file may grow. Works with `--mods` in `personarm --boot` and `personarm_sdl`, on JP disc 1 and the US release, in interpreter and recompiled modes. With no mods active, output is byte-identical. See [docs/MOD_FILES.md](docs/MOD_FILES.md) |
| Text speed option | 🟡 Disc 1 only. `--text-speed` takes `normal`, `fast` or `instant` (or `gameplay.text_speed` in a mod manifest). Built on a small, game-agnostic gameplay-patch layer. The first dialogue line takes 138 frames to appear at normal, 48 at fast and 6 at instant |
| Window, input and audio (`personarm_sdl`, optional SDL3) | 🟡 Window, keyboard/gamepad and audio work (the gamepad's left stick drives the d-pad, and button presses are logged); the full SPU and CD/XA mix plays in the window and in `--dump-audio` output, and runs with `--recomp` and `--memcard1/2`. Frame rate target (`--interp 30|60|90|120`, or `video.fps_target`): 30 presents every other frame, 60 is native (default), 90 and 120 are display-only frame interpolation that synthesizes frames from the GPU primitives; since v0.2.0 only 3D scenery is interpolated (characters, portraits and text are drawn as in the real frame, so no texture jitter); known limits: edge popping, no perspective correction, one game frame of extra latency. Since v0.3.5, `--interp display` (or `video.fps_target: "display"`, "Display (match monitor)" in the launcher) presents at the monitor's refresh rate (e.g. 144 Hz) with interpolation, and `video.vsync` works together with interpolation when the rate matches the display; G-Sync and FreeSync are not handled. The dungeon compass no longer trembles with interpolation. Unplugging a controller in use pauses the game with a notice (Persona 2 since v0.5.0, SMT IV on Native since v0.4.3; not on Classic). |
| Fast loading (game.<serial>.fast_loading, --fast-loading) | 🟡 Off by default; a launcher checkbox. CD data reads run faster (8x the sector rate, no seek wait), while movies, XA voice and music keep the real speed. Measured: about 3x less CD reading; map changes 0.75-0.9 s and battle entries 1.9-2.6 s shorter on EP (JP, US) and Innocent Sin, the rest being the games' own fades and pacing. The same disc data reaches the game; see [docs/STEP5_PROFILE.md](docs/STEP5_PROFILE.md#result-fast-loading) |
| US release (SLUS-01158) | 🟡 Boots to free movement and the main menu with English text; recompiled mode matches the interpreter. The JP release remains the primary target |
| Settings file (`settings.json`) | 🟡 In the per-user config folder, or given with `--settings <file>`; command-line flags override it. `fps_target` 30, 60, 90 and 120 all work; `language` is stored only. See [docs/SETTINGS.md](docs/SETTINGS.md) |
| Internal resolution (`--resolution-scale`) | 🟡 `1`-`4` on the software renderer, `1`-`9` or `auto` on the GPU renderer, or `video.resolution_scale` in the settings file. Stray lines and tile seams at high internal resolution are fixed (v0.2.0). 2x runs in real time on the software rasterizer; the GPU renderer (`--renderer gpu`, see below) also works with frame interpolation |
| Translation tools (`p2text`) | 🟡 Extracts and reinserts field dialogue; round-trips all of disc 1 with 0 failures. With file mods, edited dialogue shows in the running game (JP disc 1, verified on the shrine scene). Translations ship only as patches. `p2text` warns when a translated line overflows the 288 px dialogue window; US glyph widths are read from the user's disc. See [docs/TRANSLATION_TOOLS.md](docs/TRANSLATION_TOOLS.md) |
| Launcher (`PersonaRM.exe`, Rust + egui) | ✅ Settings for language (JP or US disc), frame rate 30/60/90/120, renderer, internal resolution, widescreen, window mode, volume, text speed, save folder, pause when unfocused, the "Native code (recompiled)" switch and per-game gameplay options (encounter rate, skip movies, battle speed, text speed; also F1-F4 in game) and fast loading. Starts the game with no console window and hides while you play. Lists Persona 2: Innocent Sin next to Eternal Punishment. Auto-update from GitHub Releases: SHA-256 checked, never touches settings, saves or memory cards. "Find my discs" finds and identifies your Persona 2 discs (JP, US, the disc 2 promo) and fills the fields; it checks the dump is complete. Active gameplay options (F1-F4) and fast-forward show as small on-screen badges, with a short message when you change one; "Show status icons" turns them off. Older installs with `launcher.exe` keep updating and move to the new name automatically. Controls / Hotkeys section: every shortcut can be rebound, including key combos and gamepad combos. Since v0.3.5, the "Button icons" setting on Settings > Controls (`input.glyphs`: auto, playstation, xbox, nintendo or off) shows PlayStation, Xbox or Nintendo button icons matching your pad and remapping; the icons are Input Prompts by Kenney (CC0), see THIRD_PARTY_NOTICES.md. Since v0.4.3, backups of saves and settings are kept before each game (Settings > Backups restores one), and failed starts show a clearer dialog. Since v0.5.0, the whole launcher works with a game controller: the D-pad or left stick moves, A selects and B goes back. See [docs/LAUNCHER.md](docs/LAUNCHER.md) |
| Releases | ✅ v0.1.0, v0.1.1, v0.1.2, v0.2.0, v0.2.1, v0.2.2, v0.2.3, v0.2.4, v0.2.5, v0.2.6, v0.2.7, v0.3.0, v0.3.1, v0.3.2, v0.3.3, v0.3.4, v0.3.5, v0.3.6, v0.3.7, v0.4.0, v0.4.1, v0.4.2, v0.4.3 and v0.5.0 (latest) on [GitHub Releases](https://github.com/sargon494/PersonaRM/releases): a Windows x64 zip with `PersonaRM.exe`, `personarm_sdl.exe`, `personarm_native.exe`, `libtcc.dll`, `SDL3.dll`, README, LICENSE and docs. From v0.2.6 there is also a Linux x64 `PersonaRM-v0.2.6-linux-x64.tar.gz` (tested on Ubuntu; GPU renderer not yet tested there). From v0.2.7 the GPU renderer also runs on Linux (Vulkan), tested so far only on a software Vulkan driver. From v0.3.0 the launcher also lists Persona 2: Innocent Sin and accepts `.chd` disc images. From v0.3.6, enhanced movies (`video.fmv_quality`, `--fmv-quality`, "Movie quality" on the launcher) smooth the colours and block edges of the movie pictures; it changes only the display, and `original` shows the PS1 picture. Also from v0.3.6, `video.widescreen_edges` (`--widescreen-edges`, "Room edges" on the launcher) can fade a dim blur of the room into the black at the sides in widescreen, and movies at 120 fps have much more even frame timing and cost less CPU, in both `original` and `enhanced`. On Windows, v0.2.6 repoints old `launcher.exe` shortcuts to `PersonaRM.exe` and removes `launcher.exe`; the zip still carries it so very old installs can update. No game data, BIOS or game code; you need your own disc image. **New in v0.4.0:** SMT IV early preview with the Native engine, a launcher page for SMT IV, and Eternal Punishment fixes (text speed and skip movies now work, high refresh rate keeps game speed with a VSync option, finer dither so textures no longer shimmer, laptops use the dedicated GPU). **New in v0.4.1:** Native draws on the graphics card, at full speed in the opening, Tokyo, the capital and battles, with internal resolution 1x to 8x (the launcher's Internal resolution option works on Native too). Save states and Reset work on Native, every game has an in-game menu (Esc or the controller's Guide button), SMT IV controls can be remapped, and HD texture packs work on Native. Fixes for movie sound, flicker, the first battle, crashes after many map changes and going back to the launcher. **New in v0.4.2:** SMT IV Japan and SMT IV: Apocalypse (USA and Europe) run on the Native engine as early previews, and Apocalypse can import an SMT IV save from the SD card (it reads the save, never writes it). Native draws shadows and cube maps, mipmaps and correct texture copies, and movies play at full speed. A new Movies option (Sharp by default, Smooth or Off) works for both SMT IV games; Smooth draws movies at a high internal resolution, and movie sound no longer stutters in the window. Achievements show a Steam-style pop-up in the game window and have their own section in the launcher (5 each for both Persona 2 games, 4 for SMT IV, none yet for Apocalypse), and can be set to on, quiet or off. Persona 2: character sprite pieces no longer separate in 16:9 on the GPU renderer; VSync keeps 60, 90 and 120 fps on fast displays (for example 200 Hz); PGXP also works with the software renderer at 2x to 4x and fixes trembling props and characters while walking (2x or more recommended); the mouse lines up with the pause menu in a maximized window. **New in v0.4.3:** the SMT IV USA free camera, controller touch and fast-forward (see above); Persona 2 texture filtering and true colour; achievement counts for all four games, with a badge for new unlocks; automatic backups of saves and settings before each game, with restore; clearer failure dialogs; a new version in a new folder runs its own Persona 2 program; a Linux AppImage, Windows version info and build attestations ([docs/RELEASES.md](docs/RELEASES.md)). **New in v0.5.0:** the SMT IV Classic engine is faster and needs no preparation, Native has a Single screen layout and two drawing fixes, the launcher works with a game controller, Persona 2 keeps an autosave in its own file, and unplugging a controller in use pauses Persona 2 too, with a new notice. |
| GPU renderer (`--renderer gpu`) | 🟡 On SDL_gpu (D3D12 on Windows and Vulkan on Linux). Presents directly with no readback: about 8 ms per frame at 4x and about 11 ms at 9x (4K), against about 37 ms in software at 4x. Lines and the mask run on the GPU; works with widescreen and frame interpolation. Scale 1-9 or `auto`. Fixed: portraits and text no longer jitter in menus (most visible at 120 fps). At 4x the GPU renderer now draws exactly the same image as the software renderer, with no residual shimmer on static scenes and menus. Some features still fall back to the software renderer or are missing. Since v0.3.3, an optional PGXP-style precision (`--pgxp`, or "PGXP" on the launcher's Video page; GPU renderer at 2x or more, and since v0.4.2 the software renderer at 2x to 4x, off by default) keeps the sub-pixel positions of 3D vertices and draws textures with perspective correction, so scenery wobbles much less when the camera moves forward (about 40% less at 60 Hz, about 85% less with 120 Hz frame interpolation). It works in both games. Since v0.3.4, PGXP no longer leaves cracks or misaligned textures between polygons (floors, pillars, doors). At 90 and 120 fps, characters now move with their shadows instead of jittering against the floor. In widescreen, the `auto` resolution scale also counts the wider picture (6x instead of 5x at 1080p 16:9), so textures crawl less. Fine textures that shimmer (for example lockers seen at an angle) are how the PS1 draws them; a higher scale smooths them. Since v0.4.3, optional texture filtering (`smooth` or `smooth_mip`) and true colour (`--true-color`) for Persona 2 at 2x and up. See [docs/GPU_RENDERER.md](docs/GPU_RENDERER.md) |
| Widescreen (`--widescreen`, `video.widescreen`) | 🟡 Experimental: `--widescreen 16:9` or `21:9` shows a wider 3D view. Dialogue, text and portraits over 3D keep 4:3; menus stay 4:3, and so do FMV by default. Fixed: characters no longer split apart (party members running close together no longer break apart or slide off their shadows), full-screen fades, tints and shadows cover the whole wide picture, and scenes it can't handle safely fall back to 4:3 automatically, and text keeps its shape as it moves (no jitter) and keeps every stroke at 1x. Since v0.3.5, the dungeon compass's "W" no longer flies away in widescreen. Known issue: empty room edges are visible at the sides; since v0.3.6, `video.widescreen_edges` (`--widescreen-edges`, "Room edges" on the launcher's Video page) set to `glow` fades a dim blur of the room into that black (default `off`). 4:3 is the recommended mode. Since v0.3.4, movies can fill a widescreen window: `--fmv-fill zoom` (crops top and bottom, keeps subtitles when they fit) or `stretch`, or the "Movies" setting on the launcher's Video page; the default keeps them at 4:3 with side bars. Since v0.3.7, battles in 16:9 keep characters from jumping during Persona summons (in Eternal Punishment, during attacks), keep the battle menu cursor on its menu, and no longer stretch the help line and prompts (both games). See [docs/WIDESCREEN.md](docs/WIDESCREEN.md) |
| Save states and fast-forward | ✅ F5 save, F8 load, F6/F7 slot. Deterministic. The memory card is never touched by states. A crash when loading a state saved with widescreen on is fixed; `personarm_sdl --load-state N` loads slot N at start. States load across builds as long as the save-state format has not changed; memory-card saves always carry over. A state records the disc image it was made on; a state from another image of the same game is refused, and older states still load. Hold Tab or R3 to fast-forward: up to 4x by default (`video.fast_forward_max`), 16x max. Rebindable in the launcher's Controls / Hotkeys section, including key combos such as Ctrl+S. A message on screen confirms each save, load and slot. Save states made with the older Classic (before v0.5.0) do not load. Since v0.5.0, Persona 2 also keeps an autosave in its own file, `<serial>.autosave` in the save folder: it is written when the map changes, every 5 minutes of play and on quitting. It is on by default and never touches the memory card or the numbered save state slots. See [docs/SETTINGS.md](docs/SETTINGS.md#save-states-and-fast-forward) |
| Input recording (`--record-input`) | ✅ Records a play session as a replayable `--input-script` file; the replay is byte-identical from the same starting state. See [docs/SETTINGS.md](docs/SETTINGS.md#command-line) |

## Quick start

### Play (Windows)

1. Go to [Releases](https://github.com/sargon494/PersonaRM/releases) and download the latest `PersonaRM-vX.Y.Z-windows-x64.zip` (v0.5.0 is the latest).
2. Unzip it and run `PersonaRM.exe`.
3. Set your disc `.cue` (the Japanese and/or the English US release), or let **Find my discs** find it, and press **PLAY**.

You need your own disc image, from a copy of *Persona 2: Eternal Punishment* or *Persona 2: Innocent Sin* that you own. Each release contains no game data, BIOS or game code.

The launcher sets the language (which disc is used), frame rate (30, 60, 90 or 120), renderer (Software or GPU), internal resolution, widescreen, window mode, volume, text speed, save folder and pause when unfocused. It hides while you play and comes back when the game exits. It checks GitHub Releases for updates on start; downloads are verified with SHA-256 and updates never touch your settings, saves or memory cards.

On the first PLAY for a disc, the launcher prepares native code from your own disc on your PC (about 10-15 s, then cached). Nothing from the game is downloaded or shipped. Native code works on Windows and Linux x64; see [docs/NATIVE_CODE.md](docs/NATIVE_CODE.md).

**Requirements**

- A legally obtained copy of *Persona 2: Eternal Punishment* (or *Persona 2: Innocent Sin*).
- Windows 10/11, or Linux x64 (tested on Ubuntu; needs glibc 2.35 or newer).
- For *Shin Megami Tensei IV* (early preview): your own decrypted `.3ds`/`.cci` image; nothing else to install. It has been in the releases since v0.4.0.

### Play (Linux)

1. Go to [Releases](https://github.com/sargon494/PersonaRM/releases) and download `PersonaRM-v0.5.0-linux-x64.tar.gz` (v0.5.0 is the latest).
2. Unpack it with `tar xzf PersonaRM-v0.5.0-linux-x64.tar.gz` and run `./PersonaRM` from the unpacked folder.
3. Set your disc `.cue` and press **PLAY**, as on Windows.

The AppImage (`PersonaRM-v0.5.0-x86_64.AppImage`) holds the same program in one file: `chmod +x` it and run it. How to check a download: [docs/RELEASES.md](docs/RELEASES.md).

Native code is prepared on the first PLAY, just like on Windows, and cached in `~/.cache/personarm/native`. Settings are kept in `~/.local/share/PersonaRM/PersonaRM/settings.json`, and the launcher updates itself from the tar.gz. Tested on Ubuntu (built on Ubuntu 22.04, so it needs glibc 2.35 or newer). The software renderer is tested on Linux. Since v0.2.7 the GPU renderer also runs on Linux (Vulkan), tested so far only on a software Vulkan driver; without a Vulkan driver the game uses the software renderer.

### Developer build

**Usage**

```bash
# Find disc images in a folder
personarm --scan "/path/to/your/discs"

# Check that a disc image is recognized
personarm --verify-disc "/path/to/disc1.cue"

# Open the interactive Portal (game hub and configuration)
personarm --portal

# Show every option
personarm --help
```

The SDL3 window (`personarm_sdl`) needs a build with `-DPRM_WITH_SDL3=ON` and recompiled code generated locally from your own disc. With that build, you can play disc 1 with a memory card:

```bash
personarm_sdl "/path/to/disc1.cue" --recomp --memcard1 "/path/to/card1.mcd"
```

Settings are stored in `personarm_config.json`. The SDL3 window also reads `settings.json`; see [docs/SETTINGS.md](docs/SETTINGS.md).

## Building from source

### Prerequisites

- CMake 3.20 or newer
- Ninja, or a standard Make toolchain
- Python 3 (for integration tests)
- A C++17 compiler:
  - **Windows:** Visual Studio 2022 Build Tools (MSVC) or Clang
  - **Linux:** GCC 9 or newer, or Clang

### Windows (MSVC)

Open a *Developer PowerShell for VS 2022* and run:

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

### Linux (GCC or Clang)

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```

## Testing

Tests are off by default. Enable them at configure time and run them with CTest:

```bash
cmake -S . -B build -DBUILD_TESTS=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build -C Debug --output-on-failure
```

There is also a cross-platform integration runner: `python tests/integration/run_tests.py`. Note that it rewrites `personarm_config.json`; restore the file afterwards.

Tests that need a real disc are not part of CI and are skipped when no disc is available. The developer map tour loads every field area automatically to find visual problems (every field area, 0-323, on the JP and US discs).

## Architecture

```
┌──────────────────────────────────────────────────────────────┐
│  Launcher & Portal                                           │
│  Display · Controls · Disc manager                           │
└──────────────────────────────┬───────────────────────────────┘
                               ▼
┌──────────────────────────────────────────────────────────────┐
│  Engine (central coordinator)                                │
│  Memory bus: KUSEG / KSEG0 / KSEG1 address translation       │
├──────────┬────────────┬────────────┬────────────┬────────────┤
│ Main RAM │ Scratchpad │  GPU+VRAM  │    SPU     │ Joypad/MC  │
│  2 MB    │   1 KB     │   1 MB     │ 24 voices  │ SPI 0x1F80 │
└──────────┴────────────┴────────────┴────────────┴────────────┘
```

This is the current layout. The planned target separates the PS1 machine core from the host platform and removes global singletons. Hardware details and bus routing are in [ARCHITECTURE.md](ARCHITECTURE.md).

## Documentation

| Document | Contents |
|---|---|
| [Architecture](ARCHITECTURE.md) | Hardware model, memory bus, and execution pipeline |
| [Developer Guide](docs/DEVELOPER_GUIDE.md) | Codebase walkthrough and workflow |
| [Gameplay and Controls](docs/GAMEPLAY_AND_CONTROLS.md) | Controller mapping and in-game options (planned behaviour) |
| [Project Audit](docs/PROJECT_AUDIT.md) | Technical audit and known issues |
| [Settings](docs/SETTINGS.md) | Settings file (`settings.json`): location, precedence and schema |
| [Launcher](docs/LAUNCHER.md) | The launcher: settings, play and automatic updates |
| [Release downloads](docs/RELEASES.md) | Checking a download, antivirus warnings, Linux tar.gz or AppImage |
| [Achievements](docs/ACHIEVEMENTS.md) | The achievement definitions, saves, settings and pop-up |
| [GPU Renderer](docs/GPU_RENDERER.md) | `--renderer gpu`: SDL_gpu present path, resources and measurements |
| [Widescreen](docs/WIDESCREEN.md) | Experimental wider 3D view: how it works and its known issues |
| [Movies](docs/MOVIES.md) | `video.fmv_quality`: the enhanced movie picture, what stays exact, measurements |
| [Translation Tools](docs/TRANSLATION_TOOLS.md) | `p2text`: extracting and reinserting dialogue for translation |
| [Contributing](CONTRIBUTING.md) | Bug reports, feature requests, and pull request rules |

## Contributing

Contributions are welcome. Please read [CONTRIBUTING.md](CONTRIBUTING.md) and the [Developer Guide](docs/DEVELOPER_GUIDE.md) before opening a pull request. Bug reports and feature requests go in the issue tracker.

## Legal notice

PersonaRM is an independent, unofficial project. It is not affiliated with, endorsed by, or sponsored by Atlus, Sega, Sony Interactive Entertainment, or Nintendo. The project does not distribute game discs, binaries, ROMs, or assets; users must supply their own legally obtained copy. All trademarks belong to their respective owners. [LEGAL.md](./LEGAL.md) explains what is and is not included.

## AI use

PersonaRM is developed with heavy use of AI tools: they write nearly all of the code, under the maintainer's direction and testing. [More about how AI is used](./LEGAL.md#ai-use).

## License

PersonaRM is licensed under the **GNU General Public License v3.0 or later**. See [LICENSE](./LICENSE). Third-party works it ships (Kenney's Input Prompts, SDL3, TinyCC) are listed in [THIRD_PARTY_NOTICES.md](./THIRD_PARTY_NOTICES.md).
