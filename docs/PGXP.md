# PGXP-style vertex precision (`--pgxp`, `video.pgxp`)

Off by default. Display only: RAM, VRAM, the GTE registers and everything the game sees are the same
with it on or off.

## The wobble

When the camera moves in depth (walking "up" the screen in a 3D field), PS1 scenery wobbles and its
textures swim. That is the hardware: RTPS/RTPT write the projected screen position as whole pixels
(SXY, `MAC0 >> 16`: floored and saturated to 11 bits), the game copies those words into its GP0 packets,
and the GPU interpolates UVs affinely (no depth). Neighbouring vertices snap to their pixels at
different moments, and a texture stretched over a polygon slides across it as the depth changes.

## What PGXP does

Like PGXP in DuckStation and Beetle PSX: keep the precise values the GTE computed, match them to the GP0
vertices that use them, and let the GPU renderer draw with them.

1. **GTE** (`src/cpu/gte.cpp`, `Gte::Rtp`): after each RTPS/RTPT vertex, the projection tracker
   (`Widescreen2D`, the same one the widescreen classifier and the frame interpolator use) gets the SXY
   word, the 16.16 MAC0 of X and Y before the shift and saturation (widescreen factor already applied) and
   SZ3. The point is projected again from the unrounded view-space position (`Gte::Rtp`): the GTE keeps that in
   whole units, and the textures of slowly turning scenery (the gears of an EP battle) shook.
2. **Store** (`Widescreen2D::NotePrecise` / `Precise`, `src/rendering/widescreen_2d.h`): a hash table
   of 65536 entries (8 probed slots per key, a new key takes a free or the oldest one) keyed like
   `Projected()` (the 11-bit X / Y of the vertex word), kept for the same `kKeepFrames` frames. A lookup
   is refused when the depth is 0 or the precise point is more than 2 px from the word's pixel (SXY saturated, or
   a stale entry of another vertex): the vertex is then native. Up to 4 vertices of one frame in the same
   pixel are kept as candidates, each with the numbers of the GTE commands that projected it (the three
   corners of one RTPT share one). `PrecisePolygon` gives such a vertex the candidate projected by the same
   commands as the polygon's unambiguous vertices (the nearest ones otherwise), then the one whose depth is
   nearest theirs, and depth 0 (unknown) only when every vertex of the polygon is ambiguous. Dense models
   put several vertices in one pixel at nearly the same depth (the IS field's motorbike, EP desk items):
   newest-wins gave their polygons another vertex's point, a jump of up to a pixel whenever the order in
   which the game projected them changed.
3. **GPU** (`Ps1Gpu::DrawPolygon`, `Widescreen2D::PrecisePolygon`): a polygon whose every vertex is
   known goes to the draw listener's `OnPrecise` with its precise VRAM-space positions (drawing offset
   applied) and depths. 2D keeps its integer vertices (rectangles, lines, text, widescreen HUD: no GTE
   vertex), except a character's sprite pieces (see 7): an unsqueezed piece (4:3, or widescreen in
   fallback) within a character's height above a shadow fan of the same picture is drawn at its vertex
   words plus the fraction of that fan centre's precise point, depth 0 (affine), and is logged for
   `--interp` like any precise polygon (`Ps1Gpu::SpriteShift`). The CPU rasterizer (the emulated 1x VRAM)
   is unchanged.
4. **GPU renderer** (`GpuRenderer::OnPrecise` / `FlushPending`): such a polygon is drawn with float
   positions and clip w = SZ3, so the hardware interpolates UV and colour perspective-correctly, instead of
   the exact integer lerp (`kExact`) of native polygons. With a vertex of unknown depth the polygon keeps
   its precise positions and is drawn affine (w = 1), as the PS1 draws it. The texel clamp (`UvLimits`),
   dithering, semi-transparency and the mask bit work as for any polygon. SXY floors, so native vertices
   sit half a pixel up-left of the precise ones on average; precise positions are drawn half a pixel
   up-left too, so 3D stays where sprites (placed from SXY) and native polygons expect it, and a gap to a
   native neighbour is at most half a pixel.
5. **Frame interpolation** (`--interp 90/120`): the command log gets an entry
   `[1 + 3n, 00B1000nh, x, y, w per vertex]` (x, y: signed 24 bit, 1/2048 px, vertex-word space) before
   the polygon's 3D tag. `LerpCommands` moves those positions unrounded by the vertices' precise motion
   (the mean of each vertex's agreeing votes, as the mesh logic picks them), and the replay GPU
   (`SetPrecisionReplay`) hands them to the renderer, so synthesized pictures are not snapped either.
   **Battle backdrops** (`src/rendering/backdrop.h`): a wall of textured tiles the game bends on the CPU, in whole pixels,
   before the frame's first 3D. Each corner follows a smoothed track at most 3/4 px from its pixel and is tagged
   `[1, 00D30001h]` in the log, so `--interp` moves it like 3D; it is not filtered.
6. **Widescreen**: the GTE widens X before OFX is added, so the precise X is already widened; 3D is never
   squeezed, and a squeezed 2D primitive never takes precise positions.
7. **Characters on their shadow** (squeezed pieces: widescreen; unsqueezed ones: see 3): character sprites are 2D quads
   the game places from the whole-pixel SXY of their shadow's centre (the GTE fan the widescreen classifier
   anchors them on), so with precise 3D around them they hopped a whole PS1 pixel at a time. The tracker
   keeps the shadow centre's sub-pixel offset, and a scene sprite on it is moved by that offset (less the
   half pixel precise 3D is drawn up-left by) in the high-resolution picture: the GPU renderer's exact
   squeezed X plus a Y offset (`OnSqueeze`), and the software scaled pass. 1x VRAM unchanged. With
   `--interp` the offset rides in the squeeze entry (`[5, 00AB0001h, .., dx, dy]`) and the interpolator
   redoes it for the lerped shadow fan (its lerped precise centre less its lerped word).

Debug: `PRM_PGXP_WHY=<file>` writes one line per polygon that falls back to native: frame, command,
vertex count, then per vertex `x,y,reason,dx,dy` (vertex word; reason 0 precise, 1 never projected, 2
evicted, 3 too old, 4 SZ3 0, 5 saturated, 6 precise point outside the word's pixel, dx/dy its offset).
In the EP Kismet office and the IS field walk nearly all fallbacks are the 2D character quads (reason 1/3);
3D polygons fall back only on load frames.

Where it applies: `--resolution-scale` 2 or more (or `auto`). 1x ignores it (logged as `[video] pgxp
ignored`): at 1x the picture has no sub-pixels to show, and the 1x VRAM is what the game reads back.
The software renderer's scaled pass (2x to 4x) draws a precise polygon at its precise position in
1/scale px, centred on the native pixel like the GPU renderer, with affine UV and colour (no
perspective correction there); its 1x VRAM stays native.

## Settings

| where | value |
|---|---|
| settings file | `video.pgxp`: `true` / `false` (default) |
| command line | `--pgxp` (turns it on; the file's value otherwise) |
| launcher | Video, "Precise 3D: PGXP" |

## Checked

`personarm_sdl --renderer gpu --resolution-scale 4`, walking up (pad script `up` held 200 frames) from
the EP JP Kismet office state, the IS (Rev 1) and IS (CHD) field states:

- **off**: every present byte-identical to the build before (GPU 4x, GPU 4x + `--interp 120 --widescreen
  16:9`, software 1x; 141 / 162 / 81 presents per state).
- **emulation**: save state and RAM after 300 frames identical with it on and off, with and without
  interpolation and widescreen, interpreter and native code.
- **coverage**: about 98.5% of the 3D polygons (2 or more GTE vertices) get precise positions in the IS
  field; the rest are drawn native.
- **wobble** (median deviation of tracked scenery patches from their own smooth motion, 4x pixels):
  IS field 1.11 -> 0.68, office 0.45 -> 0.35 at 60 Hz; with `--interp 120 --widescreen 16:9` IS field
  1.34 -> 0.19, office 1.27 -> 0.20. At 60 Hz the non-rigid motion between neighbouring patches roughly
  halves (IS field 0.90 -> 0.46, office 0.30 -> 0.14).
- **pictures**: no cracks between precise polygons (shared vertices take the same value), sprites,
  shadows and widescreen 2D unchanged, no glitch pictures in the interpolated sequences.

Since the table fix (Innocent Sin, Seven Sisters High 1F corridor, running: pad `left` + `cross`;
thin dark lines a PGXP-off run of the same input does not have, summed over the presents):

- GPU 4x + `--interp 120 --widescreen 16:9`: 8121 -> 190 crack pixels over 62 presents; `auto` (5x)
  10632 -> 454; 2x 2799 -> 31; 4x 60 Hz 1326 -> 126. The polygons drawn native next to precise
  neighbours went from 5-20 per frame to 0-1.
- PGXP off: every present byte-identical to v0.3.3 (EP office, IS Rev 1 and CHD field, the corridor;
  GPU 4x, 4x + interp 120 + 16:9, software 1x). Save state after 300 frames identical with PGXP on and
  off (same four states, with and without interp / widescreen, interpreter and native code).
- Courtyard door (1F, pillar and glass door; a pillar's near and far edge in one pixel): v0.3.3 drew
  about 40 of 20 000 polygons with the other vertex's depth (bent texture), the first table fix drew
  them affine next to perspective neighbours; now each takes the depth that fits (none left affine).
- Sweep (GPU 4x + interp 120 + 16:9, `--warp-map` / `--warp-battle`): IS areas 0, 3, 10, 17, 30, 50, 80,
  120, 200, 300, EP areas 5, 20, 50, 100, 200, IS battles 1 and 5, EP battle 3: no crack the v0.3.3 table
  did not already have, fewer or the same everywhere (IS area 10 1426 -> 0, EP area 5 2418 -> 0). Wobble
  as before (IS field 0.68 -> 0.63, office 0.35 -> 0.34 at 60 Hz).

## Known limitations

- Basic version: precise X/Y and perspective-correct UV/colour for GTE-projected polygons. Not done:
  depth buffer / depth-based ordering fixes, near-plane clipping of polygons behind the camera (SZ3 = 0
  polygons fall back to native), PGXP for CPU-side vertex math (vertices the game computes or moves
  itself after the GTE are native), lines.
- Matching is by value (the GP0 word equals a recent SXY), like the widescreen classifier: a vertex the
  game edits after projection uses the newest entry, or native when it does not fit; of three or more
  vertices of one frame in one pixel at different depths only the newest two are kept.
- The glass doors and pillars by the 1F courtyard door of Seven Sisters High look zig-zagged at some
  camera positions: the same with PGXP off, without widescreen and in the software renderer at 1x
  (the game's own geometry), not a PGXP effect.
- A polygon next to a native one can show a seam of up to half a pixel where they share an edge (a
  shared vertex is precise in one and native in the other). v0.3.3 had a direct-mapped table: two live
  vertices hashing to one slot (a few per frame) lost one's precision, and floors showed thin black
  cracks and tiles shifted against their neighbours wherever that happened (all over the screen, worst
  when running, at any scale, with or without interpolation and widescreen); fixed with the probed
  table. Vertices the GTE did not project (a few per frame) still make such seams, rarely.
- Gouraud colour is interpolated perspective-correctly too (as Beetle's PGXP "texture correction" does);
  on large flat-lit faces this is invisible, on steep gradients it can differ slightly from the PS1.
