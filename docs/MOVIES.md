# Movies: `video.fmv_quality`

Both games play their movies (and the Atlus logo) as MDEC streams: the game feeds compressed macroblocks to
the emulated MDEC, DMAs the decoded 16x16 RGB blocks to RAM and uploads them to VRAM, and the display shows
that VRAM as a 320x240 24bpp picture. On a modern screen that picture is blown up 4.5x (1080p) or 9x (4K),
and its compression shows: 8x8 block edges in smooth areas, and colour that changes only every 2 pixels
(the MDEC repeats each chroma sample 2x2), which makes colour edges look stepped.

`video.fmv_quality` (`--fmv-quality`, launcher Video page "Movie quality"):

| value | movie picture |
|---|---|
| `enhanced` (default) | a second, display-only decode of the same macroblocks: float IDCT, smooth chroma, light deblocking, then a Catmull-Rom upscale toward the window size |
| `original` | the PS1 picture, exactly as before this option existed |

## What stays exact

The game never sees the enhanced picture. The emulated MDEC (`hw::Mdec`) decodes exactly as before; an
observer (`mdec::MacroblockTap`, set only by `personarm_sdl`) also receives each 24bpp colour macroblock's
dequantized coefficients and its exact 768 output bytes. It changes no emulated state and is not part of save
states. Measured over the opening movies (both games, EP JP and US):

- every presented frame's exact picture (`--dump-dir`, sha256 per frame) is identical between the build before
  this option, `original` and `enhanced` (`enhanced` dumps its picture as an extra `*_e.png`);
- a save state written in the movie (QA hook `PRM_STATE_AT=N:file`) is byte-identical between `original` and
  `enhanced`;
- `original` screenshots are byte-identical to the build before this option.

## How the enhanced picture is made

`rendering/movie_enhancer.{h,cpp}` (`MovieEnhancer`):

1. **Tap.** For every macroblock the MDEC outputs, it runs a float 8x8 IDCT (the MDEC's own two-pass layout
   with exact cosines instead of the 13-bit table and its integer rounding) on the six blocks and stores the
   float Y (16x16), Cb and Cr (8x8) under a hash of the exact output bytes. A ring of 4096 macroblocks (about
   13 pictures) is kept; the decode runs a picture ahead of the display.
2. **Match.** When a 24bpp picture is shown, it is cut into 16x16 tiles; a tile whose VRAM bytes hash to a
   stored macroblock is taken from the float decode. The tile grid is found by trying the 256 phases on a row
   and a column of tiles (at most once per ~3 pictures while few tiles match), so a movie placed anywhere in
   VRAM works. A tile that matches nothing (something drawn over the movie, a picture not from the MDEC) is
   shown from its exact VRAM pixels. No match at all: the exact picture is shown.
3. **Deblocking** on the 8x8 luma block edges and the chroma (macroblock) edges, only between two decoded
   macroblocks: a step smaller than `4 + 3 x q_scale` with flat sides (`2 + q_scale`) becomes an even ramp
   over three pixels each side; larger steps are real edges and stay. Tuned on the opening movies (q_scale
   1-4 there): the block-edge index goes to ~1.0 (no visible grid) without going below it (over-smoothing).
4. **Chroma**: bilinear 4:2:0 upsampling with MPEG-1 siting (each chroma sample centred on its 2x2 luma
   pixels) instead of the MDEC's 2x2 repeat.
5. **Colour**: the MDEC's own YCbCr -> RGB factors, in float, rounded once, so colours match `original`.
6. **Upscale**: Catmull-Rom (sharp, little ringing) by a whole factor `f = min(4, shown height / 240)`,
   on one thread (SSE2 where available); the window's bilinear scaler does the rest (1.125x at 1080p, 2.25x at 4K).

Only new pictures are processed (movies change every 2-4 frames). When a game frame is presented more than once
(`fps_target` above 60 without vsync), the first present keeps the previous picture and the new one is made for
the second, in time that is otherwise idle: movie pictures appear one present later (8.3 ms at 120) but evenly. The 15bpp MDEC output is not tapped: the games'
movies are shown on a 24bpp display (99.9-100% of their tiles match a 24bpp macroblock, below); a 15bpp movie
would simply show `original` (unverified whether either game decodes 15bpp anywhere).

## Measurements

Windows 11 desktop (the machine of [STEP5_PROFILE.md](STEP5_PROFILE.md)), release build, native code, opening
movies: EP JP and US frames 1-3600 (about 800 movie pictures each), IS frames 1-900 (95 pictures).
Quality is measured on the 1x pictures (`--dump-dir`: exact `fNNNNNN_0_t999.png` vs enhanced `*_e.png`),
rows 16-223 (the movies' own black bands left out), black pictures skipped:

| metric | what it shows | IS original | IS enhanced | EP original | EP enhanced |
|---|---|---:|---:|---:|---:|
| luma block-edge index | mean luma step across 8x8 block edges / elsewhere; 1.0 = no visible grid | 1.20 | 0.99 | 1.23 | 1.04 |
| chroma macroblock-edge index | the same on Cb/Cr at the 16-px macroblock edges | 3.99 | 0.97 | 3.60 | 0.93 |
| chroma staircase | colour step inside a 2-px chroma pair / between pairs; ~0 = every colour edge is a 2-px stair | 0.02 | 0.89 | 0.03 | 0.90 |
| luma PSNR vs the PS1 picture | how close the picture stays | - | 48.0 dB (min 44.9) | - | 48.7 dB (min 43.7) |

On the window (`--screenshot`, `PRM_WINDOW_SIZE`), the mean luma step over one source pixel is 3-6% higher
with `enhanced` (EP f1500: 2.52 -> 2.61 at 1080p, 2.82 -> 2.91 at 4K; IS f850: 6.60 -> 7.03, 7.36 -> 7.81): overall
contrast is not lost to the deblocking (a whole-picture average; fine texture at block edges can still soften).
Average brightness is 0.3/255 higher, most likely from the MDEC's integer rounding.

Tiles taken from the float decode: 100% (IS) and 99.9% (EP) of the shown tiles. EP JP and US measure the
same (the movies are the same).

Cost, per new movie picture, 1920x1080 window, on a busy PC (other programs running, four runs each): display
decode (tile matching, deblocking, chroma, colour) 1.4-2.0 ms, upscale 4x on one thread plus the texture upload
2.5-3.8 ms (before: 1.8-1.9 and 5.7-6.8 ms, on four threads, same bytes). Upscale alone, best case: 0.6 ms at 2x,
1.6 ms at 4x. The tap itself is about 0.5 us per macroblock (six float IDCTs and a hash). Nothing runs outside
movies, and `original` runs none of it.

Pacing at 120 fps (EP JP opening, f600-1800, same runs): the uneven presents in movies came mostly from the emulation,
in both modes. While an MDEC DMA waited for data, every device was serviced after every instruction, so frames that
decode took up to 25 ms. The DMA now reports when the MDEC's next output is due (`DmaPort::next_request`), with the
same emulated result:

| median over the runs | `original` before | `original` now | `enhanced` before | `enhanced` now |
|---|---:|---:|---:|---:|
| emulation per frame, mean | 11.2 ms | 7.8 ms | 11.4 ms | 7.8 ms |
| present gap, standard deviation | 6.2 ms | 1.8 ms | 7.4 ms | 1.9 ms |
| new pictures shown over 1 ms late | 43% | 20% | 99% | 9% |

In the quietest run emulation took 6.6 ms, the gap deviation was 0.8 ms and 0.9% of `enhanced` pictures were late.

## Default: `enhanced`

The option is display-only: the game, VRAM, save states, frame dumps, replays and the interpolator see the
same data either way, so the default cannot break anything the game does. The enhanced picture stays within
44 dB (48 dB on average) of the PS1 picture (luma), measurably removes most of the block grid and chroma
stepping, and costs about 4-6 ms per new movie picture on the machine above. Players who want the PS1
look exactly pick `original`.

## Works with

- `video.fmv_fill` (`zoom` / `stretch`): the crop is computed on the exact 1x picture (the non-black rows),
  then applied to the upscaled one.
- `--renderer gpu` and `software`: movies take the same CPU path in both (24bpp is presented at 1x by the
  software path, see [GPU_RENDERER.md](GPU_RENDERER.md)).
- Frame interpolation (`fps_target` 90/120/display): movie frames are not interpolated; the enhanced picture
  is shown.
- `--screenshot` saves the window, so it has the enhanced picture; `--dump-dir` keeps the exact 1x picture and
  adds `*_e.png` with the enhanced 1x picture.

## Not done: HD replacement movies (mod design)

We never ship or download movie files. A later mod path for user-supplied HD versions of the movies could
work like this, building on the pieces above:

- **Files**: `<mods>/<mod>/movies/<disc file name>/` (for example `MOV/OP.STR`) holding numbered frames
  (`000123.png`, the existing PNG codec, no new dependency) or a video file decoded by an added library (only
  with a license that allows bundling, checked first). The manifest's `serial` list limits it to a disc, like
  texture mods.
- **Which movie**: the CD-ROM device knows which disc file the game is streaming (its LBA maps to an
  ISO 9660 name).
- **Which frame**: each STR sector header carries the frame number; the CD-ROM device can pass it to the host
  as the sectors stream (display-only, like the MDEC tap).
- **When**: only while the 24bpp display shows that stream's pictures (the tile matching above says so), so a
  replacement never covers anything else. The game keeps decoding its own movie: timing, XA audio sync and
  skipping stay the game's, and VRAM stays exact.
- **Size**: the replacement is drawn at its own resolution into the same present rect (`fmv_fill` applies).
