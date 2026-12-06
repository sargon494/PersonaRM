# Step 5 profile: where the frame time goes, and what to replace first

Roadmap step 5 replaces Sony PsyQ library routines with native code. Before replacing anything we
measured where the time goes, with native (recompiled) code on, in both games. Measured 2026-12-06,
release build, Windows 11 desktop, TinyCC native code (what players run). Full tables are at the end.

## Summary

| scene | ms per emulated frame | emulated GPU | guest game code | guest PsyQ library code (of it: libetc VSync wait) | other emulated hardware + runtime | host |
|---|---:|---:|---:|---:|---:|---:|
| EP field walking | 3.79 | 46% | 28% | 16% (9%) | 9% | 1% |
| EP main menu | 3.36 | 57% | 22% | 16% (11%) | 4% | 2% |
| EP battle | 2.80 | 41% | 31% | 17% (11%) | 8% | 3% |
| EP map change (loading) | 2.43 | 38% | 29% | 21% (13%) | 10% | 2% |
| EP battle entry (loading) | 2.86 | 46% | 27% | 14% (9%) | 9% | 4% |
| EP FMV (opening movie) | 7.00 | 1% | 22% | 4% (1%) | 65% (device sync 26%, MDEC 13%, DMA 12%) | 9% |
| IS field walking | 4.13 | 51% | 32% | 10% (5%) | 6% | 1% |
| IS main menu | 3.72 | 58% | 23% | 12% (9%) | 3% | 4% |
| IS battle | 5.85 | 52% | 17% | 9% (4%) | 16% (interpreter 5%) | 7% |
| IS map change (loading) | 2.61 | 47% | 29% | 13% (10%) | 7% | 4% |
| IS battle entry (loading) | 3.32 | 43% | 25% | 11% (7%) | 11% | 10% |
| IS FMV (opening movie) | 6.72 | 1% | 22% | 3% (1%) | 66% (device sync 27%, MDEC 13%, DMA 12%) | 8% |

"ms per emulated frame" is headless (`personarm --boot`, unthrottled); the frame budget is 16.7 ms. The SDL
host from the same EP field state measures 6.3 ms of emulation and 0.4-0.7 ms of present per frame
(`personarm_sdl --stats --unthrottled`, software and GPU renderer alike). Every scene runs 2-6x faster than
real time, so **CPU time is not a player problem on a desktop**; it matters for battery and weak handhelds.

What the numbers say:

1. **PsyQ library code is cheap.** All guest library code together is 3-21% of a frame, 0.1-0.5 ms. More
   than half of it is one loop: libetc `VSync()` waiting for the next vertical blank (`v_wait`, EP
   `0x80045B54`, IS `0x8003FF04`), a spin that decrements a timeout counter and polls the VBlank counter.
   libgpu, libcd, libpad, libsnd/libspu and libmcrd are each under 2.5%.
2. **The emulated hardware behind the libraries is what costs.** The software GPU rasterizer
   (`Ps1Gpu::DrawTriangle`, `PlotPixel`, `FetchTexel`) is 38-58% of every 3D or menu scene: that is the price
   of libgpu's `DrawOTag` feeding exact VRAM. In movies, two thirds of the time is the MDEC/DMA/timer
   devices being brought up to date at many small service points (MDEC DMA is paced block by block), not
   the decoding itself (`mdec::Idct` is 1.7%). Since then a waiting MDEC DMA no longer forces those service
   points ([MOVIES.md](MOVIES.md), pacing); the movie rows here are from before.
3. **Loading is CD-bound, and that is player-visible.** With the CD-ROM's read state logged per frame
   (`PRM_CDSTAT=1`), the drive is reading during most of each transition, at the real 2x speed:

   | transition (from the warp / request) | frames observed | frames with the drive reading | seconds of CD reading |
   |---|---:|---:|---:|
   | EP battle entry (event battle 1) | 350 | 177 | 3.0 |
   | EP map change (area 11) | 330 | 129 | 2.2 |
   | EP map change in the new-game run (f8985) | 315 | 129 | 2.2 |
   | IS battle entry (event battle 1) | 380 | 246 | 4.1 |
   | IS map change (area 15) | 180 | 97 | 1.6 |
   | IS first field load after the title (f2262) | 358 | 147 | 2.5 |

   The long stretches (59-85 frames without a pause) are file reads at drive speed, so a faster data
   path would shorten them; the short bursts in between are the game's own pacing.
4. **Input latency is not in libpad.** From the EP field, a Square press applied for emulated frame 18920
   is in the game's pad buffer at the end of that same frame (RAM diff against a run without the press:
   one byte, `0x80087453`), and the picture first differs at frame 18928. The 8 frames are the game's own
   logic (the field runs at 30 fps) and its double buffering. One of them is a pad copy that a replacement
   could skip (see [Result: input latency](#result-input-latency)).
5. **One libcd routine never runs natively.** On EP, code at `0x8004A95C` (libcd range) is reached only
   through a pointer, so the generator never found it: native code hands back to the interpreter there
   11.6 million times in the new-game run (3.2% of all instructions, the "interpreter" bucket). That is a
   step-4 coverage fix (add the entry), not a step-5 replacement, and cheap.

## Recommendation

Ranked by time saved x player-visible benefit / risk:

| rank | routine | what it saves | player-visible benefit | risk | verdict |
|---|---|---|---|---|---|
| 1 | **libcd data reads** (`CdRead`/`CdReadSync`, the games' FILEPOS loader) | 1.6-4.1 s of wall time per map change or battle entry (CD-reading frames above) | **High**: faster loading, the most visible thing on this list | Medium: by design it changes timing, so frame-hash identity cannot be the check. Needs a different gate: same RAM/VRAM at the first frame the destination accepts input (masked for frame counters), and XA/movie streaming left at real speed | **Do first**, as a setting defaulting to off |
| 2 | **libpress + MDEC path** (movie player overlays EP F0000/F0001, IS F0137/F0138) | up to ~4 ms per movie frame (device sync + MDEC + DMA) | **Medium-high**, but from quality, not speed: decode straight to a host texture at full precision, upscaled or replaced by HD files | High: replaces the movie loop, audio (XA) sync, skip logic | Second; plan it as an enhancement project |
| 3 | **libetc `VSync` wait** (`v_wait`) | 0.25-0.4 ms per frame, 4-13% | Low: CPU and battery only | Low: an exact fast-forward of the spin (iterations until the next device event) keeps RAM, registers and cycles identical, but it needs a hook in generated code (`Stop` does not pass the PC to `service`; the call is a direct C call), so a generator/ABI bump | Worth doing alongside a generator change, not alone |
| 4 | **libgpu** (`DrawOTag` straight to the host GPU) | up to 2-3 ms per frame (the software rasterizer) | Medium: battery; the GPU renderer already gives the visible upgrades | **Highest**: gives up exact VRAM, which save states, frame hashes, readbacks and the interpolator rely on | Not now |
| 5 | libsnd/libspu, libpad, libmcrd | < 0.15 ms per frame each | None measurable (pad: see point 4) | Low-medium | No |

**Phase 2 was not done.** No candidate is a clear winner that fits this task: the clear player-visible win
(loading, rank 1) cannot pass a "same frames" check by its nature and needs its own verification method
first, and the one exact candidate (rank 3) saves 4-13% CPU that no player sees and needs a generator/ABI
change. The quick, safe win found on the way is the step-4 libcd entry (point 5).

## Result: fast loading

Rank 1 is done as the setting `game.<serial>.fast_loading` (`--fast-loading`, a launcher checkbox; default
off, docs/SETTINGS.md). Measured 2026-12-06, same build and method as above.

**Approach: drive timing, not a libcd replacement.** `hw::CdRom` delivers data sectors 8x faster
(`kFastLoadFactor`; the seek, folded into two sector periods, and the Pause completion shrink with it) only
while Setmode has neither XA-ADPCM (bit 6) nor CD-DA (bit 0) set. Both games load in mode `0xA0` and stream
movies, XA voice and XA music in mode `0xC0`, so streams keep the real 2x timing. One more rule was needed:
at 8x the games sometimes take a sector's data later than the next sector arrives (libcd reads the 12-byte
header, the user data comes later), libcd then saw an overrun and retried from a fresh Setloc every 7-8
sectors. With fast loading on, the next sector now waits until the host has read the last one's 2048 data
bytes, at most until the real sector time; so the drive is never slower than the real one and never overruns
the host. An HLE of `CdRead` was not needed. Off is bit-identical to the previous build (RAM, VRAM, audio and
the CD read-state log hashed equal on EP boot to the movie, an EP map change and an IS battle entry).

**Times** (emulated frames at 60 per second, from the warp to the end of the last CD read of the transition;
both runs from the same state, no input; `--recomp`; wall time scales the same way):

| transition | CD-reading frames normal / fast | done after (normal / fast) | saved |
|---|---:|---:|---:|
| EP JP map change, area 11 | 129 / 41 | 327 / 274 fr (5.45 / 4.57 s) | 0.88 s |
| EP JP map change, area 3 | 87 / 26 | 138 / 90 fr | 0.80 s |
| EP JP map change, area 20 | 146 / 49 | 197 / 144 fr | 0.88 s |
| EP JP battle entry, event battle 1 | 229 / 49 | 535 / 423 fr (8.92 / 7.05 s) | 1.87 s |
| EP JP battle entry, event battle 12 | 290 / 70 | 741 / 609 fr | 2.20 s |
| EP JP main menu (Square) | 15 / 5 | 129 / 119 fr | 0.17 s |
| EP US map change, area 11 | 129 / ~40 | 328 / 275 fr | 0.88 s |
| EP US battle entry, event battle 1 | 234 / 52 | 517 / 401 fr | 1.93 s |
| IS map change, area 15 | 97 / 32 | 178 / 131 fr | 0.78 s |
| IS map change, area 5 | 135 / 49 | 320 / 275 fr | 0.75 s |
| IS map change, area 30 | 174 / 86 | 394 / 340 fr | 0.90 s |
| IS battle entry, event battle 1 | 347 / 152 | 645 / 492 fr (10.75 / 8.20 s) | 2.55 s |
| IS battle entry, event battle 12 | 424 / 218 | 694 / 554 fr | 2.33 s |
| IS main menu (Square) | 18 / 7 | 141 / 123 fr | 0.30 s |
| EP new game, first map change (f8985) | 129 / 45 | 139 / 91 fr | 0.80 s |
| IS new game, first field load after the title (f2262) | 147 / 54 | main load ends 2470 / 2439, last read 2617 / 2579 | 0.5-0.6 s |
| EP new game run, all data reads to f19700 | 731 / 204 | (inputs are scripted at fixed frames) | |
| IS new game run, all data reads to f14400 | 469 / 141 | | |

CD reading drops about 3x, but transitions shorten by 15-25%: what is left is the games' own pacing. The
loaders read into a small buffer that the game empties once per frame (with fast loading the drive reads for a
frame, pauses, and resumes the next), and fades, the battle intro animation and fixed waits run in frames.
A factor of 16, 32 or 64 (and a near-zero pause) measured within 1-2 frames of 8x, so 8x was kept. Shorter
loads beyond this need changes to the games' loaders, not to the drive.

**Correctness.**

- Same data: the sequence of sectors whose data the game read (header MSF per sector) is identical, fast vs
  normal, in all 14 warp scenes above (28 to 710 sectors each).
- RAM/VRAM at the destination: dumped at the end of loading + 60 frames in each run. VRAM: identical in 4
  scenes, under 600 pixels apart in 6 (small animated spots such as a cursor), whole display buffers apart in
  the 3 EP battles and one dark EP office (animated battle backgrounds and a lighting cycle at another phase);
  the screenshots show the same screen (e.g. the battle command menu). RAM: 270-750 bytes apart in the maps,
  menus and IS battles; of those, 75-435 are not among the bytes that change by themselves over the next 34
  frames of the normal run, and they sit in the same few blocks every time (EP `0x80075A80-0x80076100`,
  `0x80086800-0x80087700`, IS `0x80074200-0x80074600`, `0x80084500-0x80085400`, the stack at `0x801FFxxx`):
  frame-timed state such as timers, the sound sequencer and libcd's own position/retry state. EP battles (JP and US): 9-68 KB
  apart, mostly `0x80140000-0x80180000` (a working buffer of the battle scene) and frame-phase data, with the
  same screen and the same consumed sectors.
- Movies and XA: in the EP and IS new-game runs the opening movie lasts the same number of frames (EP 3522,
  IS 875), starts earlier by a whole number of frames, and its audio is sample-identical after that offset
  except for stretches shifted by one sample (22.7 us) that come back; no drift over 3522 frames. The total
  audio output is the same length (EP 14 479 733 / 14 479 732 samples, IS equal). Title-screen XA music plays
  longer in the fast run only because the scripted Start press is at a fixed frame.
- SDL host (`personarm_sdl --fast-loading`, hidden, unthrottled, interpreted, IS boot to the first field, 2700
  frames): `[settings] fast loading on`, the same audio output (3 969 034 / 3 969 036 samples), and 2311 instead
  of 2088 non-black frames (less black loading time).
- Unit tests: `tests/unit/test_cdrom.cpp` `TestFastLoading` (8x in data mode, real speed in XA and CD-DA mode,
  the wait for unread data, off unchanged, no sector skipped); settings, CLI and launcher round-trips.

Not verified: play by hand in the SDL window at real speed, the
memory-card save/load path (it is not a CD read), EP disc 2, Linux, and whether some other scene leaves data
unread on purpose and so waits the real time (harmless, just no gain). The EP libcd routine at `0x8004A95C`
(point 5) is still interpreted: the generator has no list of extra entry points to add it to (only
`CfgOptions` pointer following), so it stays a step-4 item.

## Result: input latency

Measured, nothing changed: the host polls at the right moment, and both ways to save more make the frame
pacing worse or save next to nothing. Field scenes of both games (states at EP f18900, IS f13950), scripted presses at four
consecutive frames, against a run without the press; software renderer 1x, 16:9, no vsync, hidden window.

| stage | 60 | 120 |
|---|---|---|
| event poll to emulated frame start | 0.01 ms (the poll is after the pacing wait) | same |
| frame start to the game's pad read | 6 100 of 564 480 cycles (0.2 ms of game time), once per frame: sampling later gains nothing | same |
| pad buffer to the game's own copy of it | **1 frame** (EP `0x80087453` to `0x8008381B`) | same |
| wait for the 30 Hz game tick | 0 or 1 frame | same |
| game tick to new ordering table, to drawn and flipped | 2 + 2 frames | same |
| **press read to the flip, whole frames** | **5-6** walking, **7-8** Square (menu) | same |
| poll to the first picture of that emulated frame, median | 16.2-16.3 ms (EP 8.4, IS 6.3-8.0 of it waiting) | EP 8.8-9.8, IS 10.7-10.9 ms (no wait: over the 8.33 ms slot) |
| held by the interpolator | none | 1 picture (8.3 ms) for characters and 2D; 3D then moves over 1 game frame (33 ms) |

A press also waits 0-16.7 ms for the next poll. At 90 the interpolator holds back 0 or 1 picture, depending on
which frame the flip falls; at the display's 144, at most 1. Vsync was not measured (the window is hidden).

- **Tried and rejected: dropping the held picture.** At a flip the interpolator first shows the previous game
  frame (t = 0), then t = 1/4, 1/2, 3/4. Showing 1/4, 1/2, 3/4, 1 is the same motion one picture (8.3 ms at 120)
  earlier, with identical save states. But the first picture after a flip then needs a replay (4.5-6.5 ms) in
  the slot that already holds the emulated frame (7-8 ms): gaps between presents at 120 went from sd 2.3-3.3 to
  4.3-5.6 ms (EP) and 3.0-3.4 to 6.4-6.8 ms (IS), 8 runs each. Worth another look once emulated frame + replay
  fit in 8.3 ms.
- **Not built: starting the frame later** (sleep before the poll, keep a budget of the slowest recent frame +
  2 ms). Simulated on the new-game runs at 60: mean gain 0.3-0.4 ms for 0.3-0.8 extra late frames per minute (120-frame
  window). At 120 there is no wait to move.
- **Game side, not built: the pad copy.** The games act on the pad read of the frame before. Refreshing the
  game's copy in the frame of the read would save 1 frame (16.7 ms) of the 5-8. It changes the
  frame the game sees every press, so recorded input would replay one frame off: it needs a setting.

The PC was about half busy with other work; the runs compared for pacing were at high priority and repeated.
An emulated field frame took 7-8 ms there, twice the 3.8 ms of the profile above, so the 120 figures may be
better on an idle PC.

## How it was measured (reproducible)

- **Sampler** (`src/core/sampling_profiler.*`, Windows): with `PRM_PROFILE=<file>` set, `personarm --boot`
  starts a thread that suspends the emulation thread about every 0.5 ms, walks its stack with the x64
  unwind data (TinyCC writes it for the generated DLL too), and resumes it. Generated frames are mapped
  back to the guest function they translate (`f_`/`b_`/`r_` functions from the module tables), PersonaRM
  frames are named through the `.pdb` (configure with `/Zi` and link `/DEBUG` to get them). Overhead about
  5%. Not wired into `personarm_sdl`.
- **Report** (`tools/profile/profile_report.py`): bucket = innermost non-neutral frame (an emulated
  device, the interpreter, the native runtime, host, or guest code split into PsyQ library and game code by
  address). Guest functions are ranked by *self* time (their own native code). Hardware time is not charged
  to guest functions: devices are synced lazily, so it lands on whatever function was running at the next
  service point.
- **Library map**: EP JP disc 1 ranges from the local function catalogue (string and register evidence;
  boundaries probable, the gap `0x8004CC00-0x80055A88` labelled libgte/libc/libds is unconfirmed). IS
  functions are found by `tools/profile/libmatch.py`: every IS function whose instruction shape (mnemonics
  and registers, numbers dropped) equals an EP library function (720 matched, all but 18 in the resident
  EXE). The generated C both tools read comes from `personarm_native <disc> --emit-c <dir>` into a folder
  outside the repo, never committed. Persona2Recomp (GPL, jermspeaks) was checked for symbols: its
  `symbols.toml` names only the IS boot entry, so nothing was taken from it.
- **Scenes**: EP `docs/examples/disc1_new_game_to_field.txt` (19 700 frames; FMV = scene mode 0xA, f2600-6000;
  field f18840-19240; menu f19260-19600), then from a state at f18900: `--warp-map 11`, `--warp-battle 1` with
  Circle every 60 frames. IS (fan-translated image) `docs/examples/is_new_game_to_field.txt` (14 400 frames;
  opening movie f520-1380; field f13960-14400), then from a state at f13950: `--warp-map 15`,
  `--warp-battle 1`, the main menu (Square). Loading: `PRM_CDSTAT=1` logs the CD-ROM status read bit and
  mode on every change.

```
set PRM_NATIVE_CACHE=<scratch>\native & set PRM_PROFILE=<scratch>\ep.txt
personarm --boot <ep.cue> --recomp --input-script docs/examples/disc1_new_game_to_field.txt --max-frames 19700
python tools/profile/profile_report.py <scratch>\ep.txt --game ep --scene "field:18840-19240"
python tools/profile/libmatch.py <ep emit-c dir> <is emit-c dir> > <scratch>\is_libmap.tsv
python tools/profile/profile_report.py <scratch>\is.txt --game is --libmap <scratch>\is_libmap.tsv --scene ...
```

Unverified: the library boundaries above (no PsyQ signature files were available); the CD-reading
frame counts are an upper bound on what a faster CD saves (fades and the game's own waits overlap them);
timings are from one desktop CPU.

## Tables per scene

#### EP whole run (new game to field) (f0-19700): 4.34 ms per emulated frame (154549 samples)

| bucket | ms/frame | % |
|---|---:|---:|
| GPU emulation | 1.36 | 31.4 |
| guest: game code | 1.08 | 24.9 |
| timers/IRQ/SIO/bus | 0.46 | 10.5 |
| guest: PsyQ libetc | 0.25 | 5.8 |
| DMA | 0.21 | 4.9 |
| MDEC emulation | 0.21 | 4.8 |
| host (frame, present) | 0.19 | 4.3 |
| guest: PsyQ libgte/libc/libds | 0.08 | 1.9 |
| interpreter | 0.08 | 1.9 |
| SPU emulation | 0.08 | 1.8 |
| GTE | 0.07 | 1.5 |
| CD-ROM + disc image | 0.06 | 1.3 |
| guest: PsyQ libpad | 0.06 | 1.3 |
| native runtime | 0.05 | 1.2 |
| guest: PsyQ libsnd/libspu | 0.03 | 0.7 |
| HLE BIOS | 0.03 | 0.7 |
| guest: PsyQ libcd | 0.02 | 0.4 |
| guest: PsyQ libgpu | 0.01 | 0.3 |
| guest: PsyQ libmcrd/libcard | 0.00 | 0.1 |
| guest: PsyQ libapi | 0.00 | 0.1 |
| guest: PsyQ crt0/libc | 0.00 | 0.0 |
| guest: PsyQ libgpu/libgs | 0.00 | 0.0 |

Top guest functions by self time (their own native code; *incl.* adds the device work that caught up while they ran, which lazily-synced devices make a matter of timing, not of cause):

| guest function | module | library | self ms/frame | self % | incl. % |
|---|---|---|---:|---:|---:|
| 80093070 | ovl_F0000 | game | 0.30 | 6.8 | 44.1 |
| 80045B54 | resident | libetc | 0.23 | 5.3 | 5.3 |
| 80093AA0 | ovl_F0043 | game | 0.13 | 3.0 | 3.1 |
| 800AD58C | ovl_F0042 | game | 0.11 | 2.5 | 3.1 |
| 800931D4 | ovl_F0001 | game | 0.10 | 2.4 | 21.2 |
| 8009391C | ovl_F0000 | game | 0.10 | 2.2 | 2.2 |
| 800AD798 | ovl_F0042 | game | 0.08 | 1.8 | 2.2 |
| 8009364C | ovl_F0000 | game | 0.05 | 1.2 | 1.2 |
| 800948D8 | ovl_F0000 | game | 0.04 | 0.8 | 0.8 |
| 80093238 | ovl_F0000 | game | 0.02 | 0.5 | 0.5 |
| 800443AC | resident | libpad | 0.02 | 0.5 | 0.5 |
| 80014218 | resident | game | 0.02 | 0.4 | 0.4 |
| 80012DF4 | resident | game | 0.02 | 0.4 | 0.4 |
| 80052A5C | resident | libgte/libc/libds | 0.02 | 0.4 | 0.4 |
| 800523EC | resident | libgte/libc/libds | 0.01 | 0.3 | 0.4 |

#### EP FMV (opening movie, F0000) (f2600-6000): 7.00 ms per emulated frame (43391 samples)

| bucket | ms/frame | % |
|---|---:|---:|
| timers/IRQ/SIO/bus | 1.78 | 25.5 |
| guest: game code | 1.54 | 21.9 |
| MDEC emulation | 0.88 | 12.6 |
| DMA | 0.85 | 12.1 |
| host (frame, present) | 0.62 | 8.8 |
| interpreter | 0.34 | 4.8 |
| CD-ROM + disc image | 0.22 | 3.2 |
| native runtime | 0.22 | 3.1 |
| HLE BIOS | 0.12 | 1.7 |
| SPU emulation | 0.11 | 1.6 |
| guest: PsyQ libetc | 0.09 | 1.3 |
| guest: PsyQ libpad | 0.07 | 1.0 |
| guest: PsyQ libcd | 0.06 | 0.9 |
| GPU emulation | 0.04 | 0.6 |
| guest: PsyQ libgpu | 0.03 | 0.4 |
| guest: PsyQ libsnd/libspu | 0.02 | 0.3 |
| guest: PsyQ libgte/libc/libds | 0.01 | 0.1 |
| guest: PsyQ crt0/libc | 0.00 | 0.0 |
| guest: PsyQ libmcrd/libcard | 0.00 | 0.0 |
| guest: PsyQ libapi | 0.00 | 0.0 |

Top guest functions by self time (their own native code; *incl.* adds the device work that caught up while they ran, which lazily-synced devices make a matter of timing, not of cause):

| guest function | module | library | self ms/frame | self % | incl. % |
|---|---|---|---:|---:|---:|
| 800931D4 | ovl_F0001 | game | 0.44 | 6.3 | 56.3 |
| 8009391C | ovl_F0000 | game | 0.41 | 5.9 | 5.9 |
| 8009364C | ovl_F0000 | game | 0.22 | 3.2 | 3.2 |
| 800948D8 | ovl_F0000 | game | 0.15 | 2.2 | 2.2 |
| 80093070 | ovl_F0000 | game | 0.13 | 1.8 | 8.3 |
| 80093238 | ovl_F0000 | game | 0.10 | 1.4 | 1.4 |
| 80045B54 | resident | libetc | 0.06 | 0.8 | 0.8 |
| 80093678 | ovl_F0000 | game | 0.06 | 0.8 | 0.8 |
| 800443AC | resident | libpad | 0.03 | 0.5 | 0.5 |
| 80045E58 | resident | libetc | 0.02 | 0.3 | 0.3 |
| 80046420 | resident | libcd | 0.02 | 0.2 | 0.2 |
| 8003DAB8 | resident | libsnd/libspu | 0.01 | 0.2 | 0.2 |
| 80055DB0 | resident | libgpu | 0.01 | 0.2 | 0.2 |
| 8004AA3C | resident | libcd | 0.01 | 0.2 | 0.2 |
| 80045058 | resident | libpad | 0.01 | 0.1 | 0.1 |

#### EP field walking (f18840-19240): 3.79 ms per emulated frame (2662 samples)

| bucket | ms/frame | % |
|---|---:|---:|
| GPU emulation | 1.73 | 45.6 |
| guest: game code | 1.06 | 27.9 |
| guest: PsyQ libetc | 0.36 | 9.4 |
| SPU emulation | 0.14 | 3.6 |
| guest: PsyQ libgte/libc/libds | 0.11 | 3.0 |
| GTE | 0.08 | 2.1 |
| timers/IRQ/SIO/bus | 0.08 | 2.0 |
| guest: PsyQ libpad | 0.06 | 1.6 |
| host (frame, present) | 0.05 | 1.4 |
| guest: PsyQ libsnd/libspu | 0.04 | 1.2 |
| DMA | 0.03 | 0.7 |
| guest: PsyQ libgpu | 0.02 | 0.6 |
| native runtime | 0.01 | 0.3 |
| CD-ROM + disc image | 0.01 | 0.2 |
| interpreter | 0.01 | 0.2 |
| HLE BIOS | 0.00 | 0.1 |
| guest: PsyQ libapi | 0.00 | 0.1 |
| guest: PsyQ crt0/libc | 0.00 | 0.0 |
| guest: PsyQ libcd | 0.00 | 0.0 |

Top guest functions by self time (their own native code; *incl.* adds the device work that caught up while they ran, which lazily-synced devices make a matter of timing, not of cause):

| guest function | module | library | self ms/frame | self % | incl. % |
|---|---|---|---:|---:|---:|
| 80093070 | ovl_F0000 | game | 0.35 | 9.3 | 62.8 |
| 80045B54 | resident | libetc | 0.34 | 9.0 | 9.0 |
| 80093AA0 | ovl_F0043 | game | 0.21 | 5.7 | 5.7 |
| 800AD58C | ovl_F0042 | game | 0.15 | 4.1 | 5.0 |
| 800AD798 | ovl_F0042 | game | 0.09 | 2.3 | 2.6 |
| 800443AC | resident | libpad | 0.03 | 0.7 | 0.7 |
| 800ACF18 | ovl_F0042 | game | 0.03 | 0.7 | 0.8 |
| 800B9A28 | ovl_F0042 | game | 0.03 | 0.7 | 0.7 |
| 80052A5C | resident | libgte/libc/libds | 0.02 | 0.6 | 0.6 |
| 800AD2DC | ovl_F0042 | game | 0.02 | 0.6 | 0.7 |
| 800523EC | resident | libgte/libc/libds | 0.02 | 0.5 | 0.8 |
| 8004D9AC | resident | libgte/libc/libds | 0.02 | 0.5 | 0.5 |
| 80012DF4 | resident | game | 0.02 | 0.5 | 0.5 |
| 800ACD68 | ovl_F0042 | game | 0.02 | 0.5 | 0.6 |
| 8003DAB8 | resident | libsnd/libspu | 0.02 | 0.4 | 0.4 |

#### EP main menu (f19260-19600): 3.36 ms per emulated frame (2050 samples)

| bucket | ms/frame | % |
|---|---:|---:|
| GPU emulation | 1.92 | 57.1 |
| guest: game code | 0.73 | 21.9 |
| guest: PsyQ libetc | 0.37 | 11.1 |
| guest: PsyQ libpad | 0.06 | 1.8 |
| host (frame, present) | 0.05 | 1.6 |
| timers/IRQ/SIO/bus | 0.05 | 1.4 |
| SPU emulation | 0.04 | 1.2 |
| guest: PsyQ libgte/libc/libds | 0.04 | 1.1 |
| guest: PsyQ libsnd/libspu | 0.03 | 1.0 |
| DMA | 0.02 | 0.6 |
| guest: PsyQ libcd | 0.01 | 0.3 |
| CD-ROM + disc image | 0.01 | 0.3 |
| guest: PsyQ libapi | 0.01 | 0.3 |
| interpreter | 0.00 | 0.1 |
| native runtime | 0.00 | 0.1 |
| GTE | 0.00 | 0.1 |
| guest: PsyQ libgpu | 0.00 | 0.0 |
| guest: PsyQ libmcrd/libcard | 0.00 | 0.0 |
| HLE BIOS | 0.00 | 0.0 |

Top guest functions by self time (their own native code; *incl.* adds the device work that caught up while they ran, which lazily-synced devices make a matter of timing, not of cause):

| guest function | module | library | self ms/frame | self % | incl. % |
|---|---|---|---:|---:|---:|
| 80093070 | ovl_F0000 | game | 0.45 | 13.5 | 75.4 |
| 80045B54 | resident | libetc | 0.36 | 10.7 | 10.7 |
| 80093AA0 | ovl_F0043 | game | 0.02 | 0.7 | 0.7 |
| 800443AC | resident | libpad | 0.02 | 0.6 | 0.6 |
| 8001ADC0 | resident | game | 0.02 | 0.5 | 0.5 |
| 8003DAB8 | resident | libsnd/libspu | 0.01 | 0.4 | 0.4 |
| 800A10E4 | ovl_F0691 | game | 0.01 | 0.3 | 0.3 |
| 8001B6AC | resident | game | 0.01 | 0.3 | 0.3 |
| 800AD58C | ovl_F0042 | game | 0.01 | 0.3 | 0.4 |
| 800AD798 | ovl_F0042 | game | 0.01 | 0.3 | 0.3 |
| 800267AC | resident | game | 0.01 | 0.3 | 0.3 |
| 8001B194 | resident | game | 0.01 | 0.3 | 0.3 |
| 80054E18 | resident | libgte/libc/libds | 0.01 | 0.3 | 0.3 |
| 8001F140 | resident | game | 0.01 | 0.3 | 0.3 |
| 8003B110 | resident | libsnd/libspu | 0.01 | 0.2 | 0.2 |

#### EP map change (loading) (f18910-19240): 2.43 ms per emulated frame (1449 samples)

| bucket | ms/frame | % |
|---|---:|---:|
| GPU emulation | 0.93 | 38.4 |
| guest: game code | 0.71 | 29.1 |
| guest: PsyQ libetc | 0.33 | 13.5 |
| SPU emulation | 0.11 | 4.3 |
| guest: PsyQ libsnd/libspu | 0.05 | 2.1 |
| guest: PsyQ libpad | 0.05 | 2.0 |
| guest: PsyQ libgte/libc/libds | 0.04 | 1.8 |
| timers/IRQ/SIO/bus | 0.04 | 1.7 |
| host (frame, present) | 0.04 | 1.6 |
| GTE | 0.04 | 1.4 |
| CD-ROM + disc image | 0.03 | 1.2 |
| DMA | 0.02 | 1.0 |
| guest: PsyQ libcd | 0.02 | 0.8 |
| guest: PsyQ libgpu | 0.01 | 0.5 |
| native runtime | 0.01 | 0.2 |
| guest: PsyQ libapi | 0.00 | 0.1 |
| HLE BIOS | 0.00 | 0.1 |
| MDEC emulation | 0.00 | 0.1 |
| interpreter | 0.00 | 0.1 |

Top guest functions by self time (their own native code; *incl.* adds the device work that caught up while they ran, which lazily-synced devices make a matter of timing, not of cause):

| guest function | module | library | self ms/frame | self % | incl. % |
|---|---|---|---:|---:|---:|
| 80093070 | ovl_F0000 | game | 0.38 | 15.5 | 63.1 |
| 80045B54 | resident | libetc | 0.31 | 12.9 | 12.9 |
| 800AD58C | ovl_F0042 | game | 0.07 | 2.7 | 3.7 |
| 80093AA0 | ovl_F0043 | game | 0.06 | 2.3 | 2.3 |
| 800267AC | resident | game | 0.05 | 1.9 | 1.9 |
| 800443AC | resident | libpad | 0.03 | 1.1 | 1.1 |
| 8003DAB8 | resident | libsnd/libspu | 0.02 | 0.9 | 0.9 |
| 80028BC8 | resident | game | 0.02 | 0.8 | 0.8 |
| 80026974 | resident | game | 0.01 | 0.6 | 0.6 |
| 800AD2DC | ovl_F0042 | game | 0.01 | 0.5 | 0.5 |
| 80028DB4 | resident | game | 0.01 | 0.4 | 0.4 |
| 8003E4F0 | resident | libsnd/libspu | 0.01 | 0.4 | 0.4 |
| 80026994 | resident | game | 0.01 | 0.3 | 0.3 |
| 80012DF4 | resident | game | 0.01 | 0.3 | 0.3 |
| 800459EC | resident | libetc | 0.01 | 0.3 | 0.3 |

#### EP battle entry (loading) (f18910-19260): 2.86 ms per emulated frame (1813 samples)

| bucket | ms/frame | % |
|---|---:|---:|
| GPU emulation | 1.32 | 46.0 |
| guest: game code | 0.77 | 27.0 |
| guest: PsyQ libetc | 0.26 | 9.1 |
| SPU emulation | 0.15 | 5.2 |
| host (frame, present) | 0.13 | 4.5 |
| timers/IRQ/SIO/bus | 0.06 | 1.9 |
| guest: PsyQ libsnd/libspu | 0.04 | 1.5 |
| guest: PsyQ libpad | 0.04 | 1.3 |
| guest: PsyQ libcd | 0.02 | 0.7 |
| CD-ROM + disc image | 0.02 | 0.7 |
| DMA | 0.02 | 0.7 |
| guest: PsyQ libgte/libc/libds | 0.02 | 0.6 |
| HLE BIOS | 0.01 | 0.3 |
| interpreter | 0.01 | 0.2 |
| GTE | 0.00 | 0.2 |
| guest: PsyQ libapi | 0.00 | 0.1 |
| guest: PsyQ crt0/libc | 0.00 | 0.1 |
| guest: PsyQ libgpu | 0.00 | 0.1 |

Top guest functions by self time (their own native code; *incl.* adds the device work that caught up while they ran, which lazily-synced devices make a matter of timing, not of cause):

| guest function | module | library | self ms/frame | self % | incl. % |
|---|---|---|---:|---:|---:|
| 80093070 | ovl_F0000 | game | 0.37 | 12.9 | 71.4 |
| 80045B54 | resident | libetc | 0.25 | 8.9 | 8.9 |
| 800267AC | resident | game | 0.06 | 2.1 | 2.1 |
| 800276D0 | resident | game | 0.06 | 2.0 | 2.0 |
| 800154C0 | resident | game | 0.03 | 0.9 | 0.9 |
| 800443AC | resident | libpad | 0.02 | 0.7 | 0.7 |
| 80026974 | resident | game | 0.02 | 0.7 | 0.7 |
| 800ADE84 | ovl_F0789 | game | 0.02 | 0.7 | 0.7 |
| 8009300C | ovl_F0794 | game | 0.02 | 0.7 | 0.8 |
| 8003DAB8 | resident | libsnd/libspu | 0.02 | 0.6 | 0.6 |
| 8002784C | resident | game | 0.01 | 0.5 | 0.5 |
| 80028BC8 | resident | game | 0.01 | 0.5 | 0.5 |
| 800CF024 | ovl_F0789 | game | 0.01 | 0.4 | 0.6 |
| 80093ED8 | ovl_F0046 | game | 0.01 | 0.3 | 0.3 |
| 800DCA0C | ovl_F0789 | game | 0.01 | 0.3 | 0.3 |

#### EP battle (f19260-20460): 2.80 ms per emulated frame (6015 samples)

| bucket | ms/frame | % |
|---|---:|---:|
| GPU emulation | 1.16 | 41.3 |
| guest: game code | 0.87 | 31.1 |
| guest: PsyQ libetc | 0.33 | 11.7 |
| SPU emulation | 0.08 | 2.9 |
| host (frame, present) | 0.07 | 2.6 |
| timers/IRQ/SIO/bus | 0.06 | 2.0 |
| guest: PsyQ libgte/libc/libds | 0.06 | 2.0 |
| guest: PsyQ libpad | 0.04 | 1.4 |
| guest: PsyQ libsnd/libspu | 0.03 | 1.1 |
| interpreter | 0.02 | 0.7 |
| DMA | 0.02 | 0.6 |
| GTE | 0.02 | 0.6 |
| native runtime | 0.01 | 0.5 |
| CD-ROM + disc image | 0.01 | 0.3 |
| guest: PsyQ libapi | 0.01 | 0.3 |
| guest: PsyQ libgpu | 0.01 | 0.3 |
| HLE BIOS | 0.01 | 0.2 |
| guest: PsyQ libcd | 0.00 | 0.2 |
| guest: PsyQ libgpu/libgs | 0.00 | 0.1 |
| guest: PsyQ crt0/libc | 0.00 | 0.0 |
| MDEC emulation | 0.00 | 0.0 |

Top guest functions by self time (their own native code; *incl.* adds the device work that caught up while they ran, which lazily-synced devices make a matter of timing, not of cause):

| guest function | module | library | self ms/frame | self % | incl. % |
|---|---|---|---:|---:|---:|
| 80093070 | ovl_F0000 | game | 0.34 | 12.2 | 61.3 |
| 80045B54 | resident | libetc | 0.31 | 11.2 | 11.2 |
| 8009300C | ovl_F0794 | game | 0.14 | 4.9 | 5.0 |
| 800CF024 | ovl_F0789 | game | 0.04 | 1.5 | 1.8 |
| 800DC0FC | ovl_F0789 | game | 0.03 | 0.9 | 0.9 |
| 80012DF4 | resident | game | 0.02 | 0.8 | 0.8 |
| 800DCA0C | ovl_F0789 | game | 0.02 | 0.8 | 0.8 |
| 800C256C | ovl_F0789 | game | 0.02 | 0.6 | 0.6 |
| 800B62F4 | ovl_F0789 | game | 0.01 | 0.5 | 0.5 |
| 8003DAB8 | resident | libsnd/libspu | 0.01 | 0.4 | 0.4 |
| 800443AC | resident | libpad | 0.01 | 0.4 | 0.4 |
| 80012550 | resident | game | 0.01 | 0.4 | 0.4 |
| 800CC01C | ovl_F0789 | game | 0.01 | 0.4 | 0.4 |
| 80014218 | resident | game | 0.01 | 0.3 | 0.4 |
| 800CD0CC | ovl_F0789 | game | 0.01 | 0.3 | 0.3 |

#### IS whole run (new game to field) (f0-14400): 4.54 ms per emulated frame (118114 samples)

| bucket | ms/frame | % |
|---|---:|---:|
| GPU emulation | 2.01 | 44.2 |
| guest: game code | 1.18 | 26.0 |
| guest: PsyQ libetc | 0.23 | 5.1 |
| timers/IRQ/SIO/bus | 0.21 | 4.6 |
| host (frame, present) | 0.20 | 4.3 |
| guest: PsyQ libgte/libc/libds | 0.11 | 2.4 |
| native runtime | 0.10 | 2.3 |
| GTE | 0.10 | 2.1 |
| interpreter | 0.09 | 2.1 |
| DMA | 0.08 | 1.7 |
| MDEC emulation | 0.06 | 1.3 |
| SPU emulation | 0.04 | 1.0 |
| HLE BIOS | 0.03 | 0.7 |
| CD-ROM + disc image | 0.03 | 0.6 |
| guest: PsyQ libsnd/libspu | 0.03 | 0.6 |
| guest: PsyQ libpad | 0.02 | 0.4 |
| guest: PsyQ libgpu | 0.01 | 0.2 |
| guest: PsyQ libcd | 0.01 | 0.2 |
| guest: PsyQ libapi | 0.00 | 0.1 |
| guest: PsyQ crt0/libc | 0.00 | 0.0 |
| guest: PsyQ libmcrd/libcard | 0.00 | 0.0 |
| guest: PsyQ libgpu/libgs | 0.00 | 0.0 |

Top guest functions by self time (their own native code; *incl.* adds the device work that caught up while they ran, which lazily-synced devices make a matter of timing, not of cause):

| guest function | module | library | self ms/frame | self % | incl. % |
|---|---|---|---:|---:|---:|
| 800ABFB8 | ovl_F0001 | game | 0.29 | 6.5 | 54.4 |
| 8003FF04 | resident | libetc | 0.22 | 5.0 | 5.0 |
| 80093930 | ovl_F0162 | game | 0.21 | 4.5 | 4.6 |
| 800ADA6C | ovl_F0161 | game | 0.13 | 3.0 | 3.8 |
| 800AD7C0 | ovl_F0161 | game | 0.12 | 2.6 | 3.4 |
| 800AC350 | ovl_F0161 | game | 0.06 | 1.3 | 1.3 |
| 800AC33C | ovl_F0161 | game | 0.05 | 1.2 | 1.2 |
| 80093208 | ovl_F0138 | game | 0.03 | 0.6 | 6.1 |
| 80093918 | ovl_F0137 | game | 0.03 | 0.6 | 0.6 |
| 8004DB5C | resident | libgte/libc/libds | 0.02 | 0.5 | 0.5 |
| 8004C3AC | resident | libgte/libc/libds | 0.02 | 0.5 | 0.6 |
| 8004841C | resident | libgte/libc/libds | 0.02 | 0.4 | 0.6 |
| 8003DC40 | resident | game | 0.02 | 0.4 | 0.4 |
| 800AC214 | ovl_F0161 | game | 0.02 | 0.4 | 0.4 |
| 80012E30 | resident | game | 0.02 | 0.3 | 0.3 |

#### IS FMV (opening movie) (f520-1380): 6.72 ms per emulated frame (10593 samples)

| bucket | ms/frame | % |
|---|---:|---:|
| timers/IRQ/SIO/bus | 1.81 | 26.9 |
| guest: game code | 1.46 | 21.8 |
| MDEC emulation | 0.85 | 12.7 |
| DMA | 0.82 | 12.2 |
| host (frame, present) | 0.57 | 8.5 |
| CD-ROM + disc image | 0.29 | 4.3 |
| interpreter | 0.29 | 4.2 |
| native runtime | 0.19 | 2.8 |
| SPU emulation | 0.10 | 1.5 |
| HLE BIOS | 0.10 | 1.5 |
| guest: PsyQ libetc | 0.09 | 1.3 |
| GPU emulation | 0.04 | 0.6 |
| guest: PsyQ libcd | 0.04 | 0.6 |
| guest: PsyQ libgpu | 0.02 | 0.4 |
| guest: PsyQ libpad | 0.02 | 0.3 |
| guest: PsyQ libsnd/libspu | 0.02 | 0.3 |
| guest: PsyQ libgte/libc/libds | 0.01 | 0.1 |
| guest: PsyQ crt0/libc | 0.00 | 0.0 |
| guest: PsyQ libapi | 0.00 | 0.0 |

Top guest functions by self time (their own native code; *incl.* adds the device work that caught up while they ran, which lazily-synced devices make a matter of timing, not of cause):

| guest function | module | library | self ms/frame | self % | incl. % |
|---|---|---|---:|---:|---:|
| 80093208 | ovl_F0138 | game | 0.41 | 6.1 | 59.0 |
| 80093918 | ovl_F0137 | game | 0.40 | 6.0 | 6.0 |
| 80093648 | ovl_F0137 | game | 0.19 | 2.9 | 2.9 |
| 80094794 | ovl_F0137 | game | 0.16 | 2.4 | 2.4 |
| 800ABFB8 | ovl_F0001 | game | 0.13 | 2.0 | 8.1 |
| 8003FF04 | resident | libetc | 0.06 | 0.9 | 0.9 |
| 80093234 | ovl_F0137 | game | 0.05 | 0.7 | 0.7 |
| 80093674 | ovl_F0137 | game | 0.04 | 0.7 | 0.7 |
| 8003DC40 | resident | game | 0.03 | 0.4 | 0.4 |
| 800379B8 | resident | libsnd/libspu | 0.02 | 0.3 | 0.3 |
| 80040208 | resident | libetc | 0.01 | 0.2 | 0.2 |
| 80051480 | resident | libgpu | 0.01 | 0.2 | 0.2 |
| 80050EB0 | resident | libgpu | 0.01 | 0.2 | 0.2 |
| 80046C0C | resident | libcd | 0.01 | 0.1 | 0.1 |
| 8003DA30 | resident | game | 0.01 | 0.1 | 0.1 |

#### IS field walking (f13960-14400): 4.13 ms per emulated frame (3289 samples)

| bucket | ms/frame | % |
|---|---:|---:|
| GPU emulation | 2.10 | 50.8 |
| guest: game code | 1.30 | 31.5 |
| guest: PsyQ libetc | 0.23 | 5.6 |
| GTE | 0.15 | 3.6 |
| guest: PsyQ libgte/libc/libds | 0.13 | 3.2 |
| timers/IRQ/SIO/bus | 0.05 | 1.2 |
| host (frame, present) | 0.04 | 1.1 |
| SPU emulation | 0.03 | 0.7 |
| guest: PsyQ libsnd/libspu | 0.02 | 0.5 |
| DMA | 0.02 | 0.5 |
| guest: PsyQ libpad | 0.02 | 0.5 |
| guest: PsyQ libgpu | 0.01 | 0.3 |
| native runtime | 0.01 | 0.2 |
| CD-ROM + disc image | 0.01 | 0.1 |
| guest: PsyQ libapi | 0.00 | 0.1 |
| guest: PsyQ libgpu/libgs | 0.00 | 0.1 |
| HLE BIOS | 0.00 | 0.1 |
| interpreter | 0.00 | 0.1 |
| guest: PsyQ libcd | 0.00 | 0.0 |

Top guest functions by self time (their own native code; *incl.* adds the device work that caught up while they ran, which lazily-synced devices make a matter of timing, not of cause):

| guest function | module | library | self ms/frame | self % | incl. % |
|---|---|---|---:|---:|---:|
| 800ABFB8 | ovl_F0001 | game | 0.29 | 7.0 | 61.3 |
| 80093930 | ovl_F0162 | game | 0.26 | 6.4 | 6.4 |
| 8003FF04 | resident | libetc | 0.22 | 5.4 | 5.4 |
| 800ADA6C | ovl_F0161 | game | 0.17 | 4.1 | 5.2 |
| 800AD7C0 | ovl_F0161 | game | 0.15 | 3.6 | 4.9 |
| 800AC350 | ovl_F0161 | game | 0.08 | 2.0 | 2.0 |
| 800AC33C | ovl_F0161 | game | 0.06 | 1.5 | 1.5 |
| 8004841C | resident | libgte/libc/libds | 0.03 | 0.8 | 1.2 |
| 800AC214 | ovl_F0161 | game | 0.03 | 0.7 | 0.7 |
| 8004C3AC | resident | libgte/libc/libds | 0.03 | 0.6 | 0.9 |
| 80012E30 | resident | game | 0.02 | 0.5 | 0.5 |
| 8004DB5C | resident | libgte/libc/libds | 0.02 | 0.5 | 0.5 |
| 800B8994 | ovl_F0161 | game | 0.02 | 0.5 | 0.5 |
| 8003DC40 | resident | game | 0.02 | 0.5 | 0.5 |
| 800AD054 | ovl_F0161 | game | 0.02 | 0.4 | 0.6 |

#### IS main menu (f14010-14800): 3.72 ms per emulated frame (5324 samples)

| bucket | ms/frame | % |
|---|---:|---:|
| GPU emulation | 2.16 | 58.0 |
| guest: game code | 0.84 | 22.6 |
| guest: PsyQ libetc | 0.34 | 9.3 |
| host (frame, present) | 0.14 | 3.7 |
| guest: PsyQ libgte/libc/libds | 0.04 | 1.2 |
| timers/IRQ/SIO/bus | 0.04 | 1.0 |
| SPU emulation | 0.03 | 0.9 |
| GTE | 0.03 | 0.9 |
| guest: PsyQ libsnd/libspu | 0.02 | 0.6 |
| guest: PsyQ libpad | 0.01 | 0.4 |
| guest: PsyQ libapi | 0.01 | 0.3 |
| DMA | 0.01 | 0.3 |
| CD-ROM + disc image | 0.01 | 0.2 |
| guest: PsyQ libgpu | 0.01 | 0.2 |
| guest: PsyQ libcd | 0.00 | 0.1 |
| native runtime | 0.00 | 0.1 |
| HLE BIOS | 0.00 | 0.1 |
| MDEC emulation | 0.00 | 0.1 |
| guest: PsyQ libgpu/libgs | 0.00 | 0.1 |
| guest: PsyQ libmcrd/libcard | 0.00 | 0.0 |
| interpreter | 0.00 | 0.0 |

Top guest functions by self time (their own native code; *incl.* adds the device work that caught up while they ran, which lazily-synced devices make a matter of timing, not of cause):

| guest function | module | library | self ms/frame | self % | incl. % |
|---|---|---|---:|---:|---:|
| 800ABFB8 | ovl_F0001 | game | 0.37 | 10.0 | 73.9 |
| 8003FF04 | resident | libetc | 0.34 | 9.1 | 9.1 |
| 80093930 | ovl_F0162 | game | 0.07 | 2.0 | 2.0 |
| 800ADA6C | ovl_F0161 | game | 0.05 | 1.3 | 1.7 |
| 800AD7C0 | ovl_F0161 | game | 0.03 | 0.9 | 1.2 |
| 8003DC40 | resident | game | 0.02 | 0.7 | 0.7 |
| 800AC350 | ovl_F0161 | game | 0.02 | 0.6 | 0.6 |
| 800AC33C | ovl_F0161 | game | 0.01 | 0.4 | 0.4 |
| 800A20E4 | ovl_F1090 | game | 0.01 | 0.4 | 0.4 |
| 8001DB9C | resident | game | 0.01 | 0.3 | 0.3 |
| 800379B8 | resident | libsnd/libspu | 0.01 | 0.3 | 0.3 |
| 8003FCEC | resident | game | 0.01 | 0.2 | 0.2 |
| 80012E30 | resident | game | 0.01 | 0.2 | 0.2 |
| 8001DF14 | resident | game | 0.01 | 0.2 | 0.2 |
| 80018030 | resident | game | 0.01 | 0.2 | 0.2 |

#### IS map change (loading) (f13960-14140): 2.61 ms per emulated frame (861 samples)

| bucket | ms/frame | % |
|---|---:|---:|
| GPU emulation | 1.23 | 47.3 |
| guest: game code | 0.75 | 28.6 |
| guest: PsyQ libetc | 0.27 | 10.5 |
| host (frame, present) | 0.09 | 3.5 |
| CD-ROM + disc image | 0.07 | 2.8 |
| timers/IRQ/SIO/bus | 0.04 | 1.4 |
| GTE | 0.03 | 1.3 |
| SPU emulation | 0.03 | 1.2 |
| guest: PsyQ libcd | 0.02 | 0.9 |
| guest: PsyQ libsnd/libspu | 0.02 | 0.7 |
| guest: PsyQ libpad | 0.02 | 0.6 |
| DMA | 0.02 | 0.6 |
| guest: PsyQ libgte/libc/libds | 0.02 | 0.6 |
| guest: PsyQ libmcrd/libcard | 0.00 | 0.1 |
| HLE BIOS | 0.00 | 0.1 |

Top guest functions by self time (their own native code; *incl.* adds the device work that caught up while they ran, which lazily-synced devices make a matter of timing, not of cause):

| guest function | module | library | self ms/frame | self % | incl. % |
|---|---|---|---:|---:|---:|
| 800ABFB8 | ovl_F0001 | game | 0.35 | 13.2 | 67.5 |
| 8003FF04 | resident | libetc | 0.26 | 9.9 | 9.9 |
| 8002492C | resident | game | 0.08 | 3.0 | 3.0 |
| 80093930 | ovl_F0162 | game | 0.05 | 2.0 | 2.1 |
| 80024970 | resident | game | 0.04 | 1.6 | 1.6 |
| 8002642C | resident | game | 0.04 | 1.5 | 1.5 |
| 800AD7C0 | ovl_F0161 | game | 0.04 | 1.4 | 2.1 |
| 80026618 | resident | game | 0.03 | 1.0 | 1.0 |
| 8003DC40 | resident | game | 0.02 | 0.7 | 0.7 |
| 800225C0 | resident | game | 0.01 | 0.5 | 0.5 |
| 800406BC | resident | libetc | 0.01 | 0.3 | 0.3 |
| 800227B4 | resident | game | 0.01 | 0.3 | 0.3 |
| 800ADA6C | ovl_F0161 | game | 0.01 | 0.3 | 0.3 |
| 800AD268 | ovl_F0161 | game | 0.01 | 0.3 | 0.7 |
| 8003FCEC | resident | game | 0.01 | 0.2 | 0.2 |

#### IS battle entry (loading) (f13960-14340): 3.32 ms per emulated frame (2298 samples)

| bucket | ms/frame | % |
|---|---:|---:|
| GPU emulation | 1.44 | 43.4 |
| guest: game code | 0.83 | 25.1 |
| host (frame, present) | 0.31 | 9.5 |
| guest: PsyQ libetc | 0.24 | 7.4 |
| timers/IRQ/SIO/bus | 0.11 | 3.4 |
| interpreter | 0.08 | 2.3 |
| CD-ROM + disc image | 0.07 | 2.2 |
| SPU emulation | 0.04 | 1.1 |
| guest: PsyQ libgte/libc/libds | 0.03 | 1.0 |
| guest: PsyQ libcd | 0.03 | 0.8 |
| native runtime | 0.02 | 0.7 |
| HLE BIOS | 0.02 | 0.7 |
| guest: PsyQ libsnd/libspu | 0.02 | 0.6 |
| guest: PsyQ libpad | 0.02 | 0.5 |
| DMA | 0.02 | 0.5 |
| guest: PsyQ libgpu | 0.01 | 0.4 |
| guest: PsyQ libapi | 0.00 | 0.1 |
| GTE | 0.00 | 0.1 |
| MDEC emulation | 0.00 | 0.1 |
| guest: PsyQ libmcrd/libcard | 0.00 | 0.0 |

Top guest functions by self time (their own native code; *incl.* adds the device work that caught up while they ran, which lazily-synced devices make a matter of timing, not of cause):

| guest function | module | library | self ms/frame | self % | incl. % |
|---|---|---|---:|---:|---:|
| 800ABFB8 | ovl_F0001 | game | 0.40 | 11.9 | 65.8 |
| 8003FF04 | resident | libetc | 0.23 | 7.0 | 7.0 |
| 8009300C | ovl_F0005 | game | 0.04 | 1.3 | 1.5 |
| 80024D48 | resident | game | 0.04 | 1.2 | 1.2 |
| 80014D10 | resident | game | 0.03 | 0.8 | 0.8 |
| 80024794 | resident | game | 0.02 | 0.7 | 0.7 |
| 8002642C | resident | game | 0.02 | 0.7 | 0.7 |
| 800250BC | resident | game | 0.02 | 0.7 | 0.7 |
| 800C2D7C | ovl_F0001 | game | 0.02 | 0.5 | 0.6 |
| 8003DC40 | resident | game | 0.01 | 0.4 | 0.4 |
| 800379B8 | resident | libsnd/libspu | 0.01 | 0.3 | 0.3 |
| 800AD2B8 | ovl_F0001 | game | 0.01 | 0.3 | 0.3 |
| 800C291C | ovl_F0001 | game | 0.01 | 0.3 | 0.3 |
| 80094050 | ovl_F0165 | game | 0.01 | 0.3 | 0.3 |
| 8002492C | resident | game | 0.01 | 0.3 | 0.3 |

#### IS battle (f14340-16200): 5.85 ms per emulated frame (19707 samples)

| bucket | ms/frame | % |
|---|---:|---:|
| GPU emulation | 3.02 | 51.6 |
| guest: game code | 1.00 | 17.1 |
| host (frame, present) | 0.41 | 7.1 |
| interpreter | 0.30 | 5.2 |
| guest: PsyQ libetc | 0.25 | 4.3 |
| timers/IRQ/SIO/bus | 0.22 | 3.8 |
| guest: PsyQ libgte/libc/libds | 0.14 | 2.4 |
| SPU emulation | 0.14 | 2.4 |
| HLE BIOS | 0.09 | 1.6 |
| native runtime | 0.06 | 1.0 |
| guest: PsyQ libsnd/libspu | 0.05 | 0.8 |
| GTE | 0.04 | 0.7 |
| CD-ROM + disc image | 0.03 | 0.5 |
| guest: PsyQ libcd | 0.03 | 0.4 |
| DMA | 0.02 | 0.4 |
| guest: PsyQ libpad | 0.02 | 0.3 |
| guest: PsyQ libgpu | 0.01 | 0.2 |
| guest: PsyQ libapi | 0.01 | 0.2 |
| MDEC emulation | 0.00 | 0.0 |
| guest: PsyQ libgpu/libgs | 0.00 | 0.0 |
| guest: PsyQ crt0/libc | 0.00 | 0.0 |

Top guest functions by self time (their own native code; *incl.* adds the device work that caught up while they ran, which lazily-synced devices make a matter of timing, not of cause):

| guest function | module | library | self ms/frame | self % | incl. % |
|---|---|---|---:|---:|---:|
| 800ABFB8 | ovl_F0001 | game | 0.33 | 5.6 | 62.9 |
| 8003FF04 | resident | libetc | 0.24 | 4.0 | 4.0 |
| 8009300C | ovl_F0005 | game | 0.16 | 2.7 | 3.1 |
| 800C2D7C | ovl_F0001 | game | 0.05 | 0.8 | 0.8 |
| 800D7648 | ovl_F0001 | game | 0.04 | 0.6 | 0.7 |
| 80012E30 | resident | game | 0.04 | 0.6 | 0.6 |
| 800C291C | ovl_F0001 | game | 0.03 | 0.5 | 0.5 |
| 800B53C4 | ovl_F0001 | game | 0.03 | 0.5 | 0.5 |
| 80049C8C | resident | libgte/libc/libds | 0.03 | 0.5 | 0.5 |
| 80048A4C | resident | libgte/libc/libds | 0.03 | 0.5 | 0.5 |
| 8003DC40 | resident | game | 0.02 | 0.4 | 0.4 |
| 800D4274 | ovl_F0001 | game | 0.02 | 0.3 | 0.3 |
| 800D8050 | ovl_F0001 | game | 0.02 | 0.3 | 0.4 |
| 800126A0 | resident | game | 0.02 | 0.3 | 0.3 |
| 80047F7C | resident | libgte/libc/libds | 0.02 | 0.3 | 0.3 |

