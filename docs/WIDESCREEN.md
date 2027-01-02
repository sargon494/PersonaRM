# Widescreen (prototype)

`--widescreen 16:9` (or `21:9`, or any `W:H` at least 4:3) shows more of the 3D scene at the left and
right instead of stretching the 4:3 picture. Settings file: `video.widescreen` (`off` by default, see
[SETTINGS.md](SETTINGS.md)). The boot harness takes the same flag: `personarm --boot <cue> --widescreen 16:9`.

Status: works well on the 3D field and battle scenes of disc 1; dialogue boxes, text and character
portraits drawn on a 3D scene keep their 4:3 proportions and layout, centred (see "2D over 3D").
Details below.

## Approach: emulator-side GTE widescreen

How the game projects (disc 1 JP, `--boot` log line `gte H=... OFX=... OFY=...`, printed whenever the
values seen at the end of a frame change):

| frames | H | OFX | OFY | what |
|---|---|---|---|---|
| 19 .. 6180 | 1000 | 0 | 0 | library defaults; title, opening, name entry are 2D/FMV (no projections drawn) |
| 6181 .. 19700 | 1024 | 160 | 120 | every 3D scene of the run (shrine, ceremony, Kismet floors, editor's office) |

So the field camera is a plain `H=1024` projection centred on a 320x240 screen (OFX=160, OFY=120). The
3D code lives in overlays (GHIDRA_ANALYSIS GH-011/GH-014: ~700 GTE commands in 123 overlay files on
disc 1), so patching the game's projection would mean one patch per overlay, and the GTE has a single
`H` for both axes (changing it zooms, it does not widen).

Instead the emulator changes what RTPS/RTPT return, as DuckStation's "GTE widescreen hack" does:

```
SX = OFX + (H/SZ * IR1) * num/den      num/den = (4/3) / (W/H) = 4H / 3W   (16:9: 3/4, 21:9: 9/16)
SY = OFY +  H/SZ * IR2                  (unchanged)
```

The picture the game draws is still 320 px wide, but it now covers a W:H field of view; the host
shows it at W:H, so 3D objects keep their proportions and the sides show what was off screen.
Code: `Gte::SetWidescreen` (`src/cpu/gte.{h,cpp}`); the recompiled path calls the same `Gte`.

No per-game patch is needed and none was added. Widening the drawing area instead (rendering into a
wider buffer) was not attempted: the game draws into fixed 320x240 VRAM buffers next to its textures,
so it needs a renderer that rasterises outside VRAM, which the software path does not have.

### Host presentation

`personarm_sdl` opens the window at W:H and presents 3D frames at W:H. It presents 4:3 (pillarboxed)
when:

- the display is 24 bpp (FMV / MDEC pictures; unless `video.fmv_fill` says otherwise, below), or
- the GTE has projected nothing in the last 30 frames (`Widescreen2D::Wide`): 2D-only screens such as
  the title, the opening and the main menu keep their real aspect.

With the option off nothing changes: same GTE results, same GPU output, same window, same 4:3 rectangle.

### Movies: `video.fmv_fill`

Movies (the 24 bpp display, the same test as above) can fill the W:H window instead
(`--fmv-fill`, settings `video.fmv_fill`, launcher Video page "Movies"):

| value | movie frames |
|---|---|
| `off` (default) | 4:3 with black bars at the sides, as before (output byte-identical) |
| `zoom` | scaled up to the window width at the movie's own aspect; top and bottom cropped (16:9: 180 of 240 rows, 30 off each side; 21:9: 137 rows) |
| `stretch` | the whole picture stretched to W:H (wider shapes; the movie's own thin black bands, rows 0..7 and 232..239, stay) |

Only the 24 bpp frames change: the title, menus and other 2D screens keep their 4:3 picture, 3D keeps W:H.
`zoom` crops equally top and bottom, except when everything non-black in the picture fits in the rows it
shows: then it moves the crop the least that keeps it all. The non-black rows are counted since the last
all-black picture and only grow, so the crop does not jitter inside a shot. Measured on the real movies
(320x240 24 bpp): the Eternal Punishment JP and Innocent Sin intros and the EP opening are full-frame
(content rows 8..231, so the centred crop); the Atlus logo is a band in the middle (58..181, centred,
nothing lost); the translated Innocent Sin poem (f1805-2264, text 94..224 with English subtitles at
198..224) shifts the crop down to rows 45..224 so the subtitles stay. Subtitles burned into the bottom of
a full-frame movie are cut by `zoom` (no room for them); use `stretch` or `off` there. With
`integer_scaling` the zoomed movie is a whole multiple of its 180 shown rows. Software and `--renderer
gpu` behave the same (movies are converted at 1x in both), so does frame interpolation. With
`video.fmv_quality` `enhanced` ([MOVIES.md](MOVIES.md)) the crop is computed on the exact 1x picture and
applied to the upscaled one.

The host GPU renderer (`--renderer gpu`, [GPU_RENDERER.md](GPU_RENDERER.md)) gets the same picture: the
software rasterizer reports each squeezed 2D primitive and line to it, so 2D over 3D keeps 4:3 there too
(checked at f6700, 16:9, 4x).

### Room edges: `video.widescreen_edges`

`--widescreen-edges`, settings `video.widescreen_edges`, launcher Video page "Room edges": `off` (default: the
black void, as before) or `glow`.

**Measured** (map tour at 16:9, the last lit frame of each area 300-600 frames after the warp, each distinct
picture once; "void" = nothing opaque drawn since the game's black screen clear, so dark scenery, wipes and
other drawn black do not count). The side bands are the 40 px at each side the 4:3 view did not show:

| | EP JP disc 1 | Innocent Sin (translated) |
|---|---|---|
| distinct scenes | 256 | 332 |
| void in more than 2 / 10 / 25 / 50% of the side bands | 207 / 171 / 121 / 51 | 273 / 251 / 190 / 74 |
| sides that are void from top to bottom | 41 of 512 | 65 of 664 |
| side void on rows already void at the 4:3 picture's edge | 76% | 78% |
| of the scenes over 10%: the 4:3 view itself has (almost) no void, under 1% | 7 | 8 |
| over 25% of the side bands drawn, but black | 14 | 20 |

So most of it is not new: the sets stand on black and the 4:3 game shows that black at its own edge too.
That rules out narrowing the view (it would help 15 scenes of 588) and filling only the rows that 4:3
filled (the halo would start halfway along a set's outline).

**`glow`** (`src/rendering/edge_fill.h`): void pixels get the blurred colour of the set around them (sigma 32 px)
at 35%, fading to black with distance. It eases in across the old 4:3 edge (from 32 px inside to 16 px outside
it), so the middle keeps the game's black. `Ps1Gpu::TrackDrawn` keeps the coverage per VRAM pixel; blended
layers (fades, tints) do not fill the void, and HUD 2D is ignored as a light source, so a portrait does
not make it pulse. 1-px cracks between a set's polygons have almost no void around them and get none. There is no state or smoothing in time: it is a continuous function of the picture, also
computed for each interpolated one. It is a layer blended (MAX) over the picture in the window, so VRAM, save
states and `--dump-dir` are unchanged, and it works with both renderers (at 1x detail). `--screenshot` shows it.
About 0.45 ms per presented picture (software 1x), 0.9 ms with `--renderer gpu`.
Sets staged on black on purpose (the ceremony, f9500-11500) get the halo at the sides too.

### 2D over 3D

The GPU only sees final screen coordinates, so 2D drawn on a W:H frame would be 33% too wide at 16:9.
The emulator tells 2D from 3D the way PGXP / DuckStation do: every screen XY that RTPS/RTPT produce is
noted (`Gte::SetProjectionTracker`, a 2048x2048 table of the frame each position was last projected in,
kept 2 frames), and the software rasterizer looks up the GP0 vertex words of each primitive. Then
(`src/rendering/widescreen_2d.h`, only while `Scene()`: the GTE projected in the last 30 frames):

| primitive | how it is recognised | what happens |
|---|---|---|
| 3D polygon / line | 2 or more vertices are recent GTE output (one match is treated as chance: a glyph on a stale projected point; so are 2 of a textured quad, unless a third corner is halfway to another projected point: a sprite over dense scenery), or a quarter of a GTE quad split on the CPU (one GTE corner, its neighbours halfway to other projected corners: the cubes of the Innocent Sin battles 26-29) | drawn as sent (already widened by the GTE) |
| background | 2D drawn before the frame's first 3D primitive (a frame starts at E3h / E4h, the game's PutDrawEnv, unless the drawing area went elsewhere and comes back, before the next VBlank, to the area of the frame's 3D: Innocent Sin battles draw into a texture between the 3D and the HUD; or unless the new area is a window inside the 3D's, as a battle prompt's clip: HUD); e.g. the battle panorama wall, built by the CPU. Back in the 3D's area after such a texture pass, a texture drawn as background in the last frames over a shadow fan, and never drawn as HUD in an ordinary frame, stays background (IS battle characters, drawn before the floor and again after a summon's texture pass); one that is a scene sprite stays a scene sprite | drawn as sent: stays full width |
| screen-anchored overlay | 2D that is not a scene sprite and reaches to within 4 px of the left or right edge of the drawing area (unless its texture was already drawn as HUD: a compass letter turned to the edge; or it is textured and at most 16 px wide: the battle menus' hand cursor), or covers 15/16 of its width (fades, flashes, tints, the school corridor's darkening vignette, a wipe's black rows, letterbox bars); then every untextured 2D primitive right after it, until a textured one, a 3D one or another GP0 command (the vignette's inner ring, a wipe's soft edge lines). A line starts one only if it spans the whole width | drawn as sent: the 4:3-wide layer is shown stretched over the whole wide picture |
| scene sprite | textured 2D after a 3D primitive in the stream (the ordering table interleaves it with the 3D): field and battle characters are flat quads placed at a projected point. An opaque untextured polygon drawn right after a piece and inside it makes that piece's texture HUD (the Innocent Sin dungeon compass: ring drawn right after the floor, player marker inside it; a character has no untextured pieces) | X squeezed by 4H/3W (3/4 at 16:9, the GTE factor) around one anchor per character: consecutive pieces within 16 px of each other are one character, unless a piece with another palette pair (CLUT >> 1: two 16-colour palettes side by side) lies over another shadow fan: then it starts the next character, so a party bunched up while running is not merged (a corpse's blood pool, with no shadow of its own, stays with the corpse); the anchor is the centre of the character's shadow (a GTE triangle fan drawn shortly before, under the pieces) or else the first piece's centre. Every piece keeps its offset from the anchor scaled by num/den, so arms and heads stay on the body |
| HUD | any other 2D: after a non-drawing GP0 command (texpage, upload, fill, copy), after a line or an untextured 2D primitive | X squeezed toward the centre of the drawing area: the 4:3 layout sits in the middle of the wide picture |

A battle menu window that opens or closes is held for half a second as a picture: a VRAM copy of its part of the frame,
drawn back as a 15-bit sprite. `Ps1Gpu::HeldWindow` copies the window where it was drawn (squeezed) and turns the sprite
into a copy back, so it is neither cut nor squeezed twice, and keeps the high resolution.

Textured 2D keeps its scene-sprite / HUD decision per texture (texpage + CLUT): it flips only after the
stream has disagreed for 8 frames in a row, so a portrait or a font never alternates between two places.

**4:3 safety net.** A semi-transparent 2D primitive at least 3/4 of the width wide that is neither
screen-anchored nor centred (its middle more than 1/16 of the width off the screen centre) cannot be
placed. The scene then falls back to 4:3: the GTE stops widening, nothing is squeezed and the host shows
4:3 with pillarbox bars, as for menus. It stays 4:3 until no such primitive has been drawn for 120
frames (2 s), so it cannot flicker. Each fallback is logged once:
`[WIDESCREEN] frame N: 2D layer x A..B y C is neither centred nor screen-anchored; showing 4:3`. The
frame that triggers it is still shown wide (the GTE had already projected it).

Rectangles (sprites) are never 3D. Lines and polylines use the same rules. Per primitive kind on disc 1:

- **dialogue box frame and text**: the gouraud box fill, its border lines and the glyph rectangles come
  after a VRAM copy / glyph uploads, so they are HUD: centred, 4:3 proportions.
- **portraits** (Maya at f13500, Mizuno at f16500-18000, the old man at f10500): textured quads drawn in
  the HUD part of the stream: centred with the box, 4:3 proportions.
- **field / battle characters**: scene sprites: right shape, right place.
- **battle message box** ("悪魔が話し掛けてきた！"): follows the battle sprites directly, but its border is a
  polyline, which ends the scene run: HUD.
- **menus, FMV, title**: no projection, so `Wide()` is false: nothing is squeezed and the host shows 4:3
  (unchanged fallback).

No per-game patch was needed.

## Validation (disc 1 JP, `docs/examples/disc1_new_game_to_field.txt`)

Runs: `personarm --boot ... --input-script docs/examples/disc1_new_game_to_field.txt --max-frames 19700
--dump-frames <dir> --every 50`, with and without `--widescreen 16:9`, plus one at `21:9` and
`personarm_sdl --hidden --unthrottled --screenshot` at frames 1500, 18950 and 19450. The `--boot`
frames stay 320x240 (anamorphic); for viewing they were resized to 853x480. Frames are not committed.

**Off = unchanged** (re-checked for fix/widescreen-2: the 394 frames f50..f19700 of
`disc1_new_game_to_field.txt` and 400 consecutive corridor frames are byte-identical to main). All 394 dumped frames (f50..f19700) of the new build without the flag are
byte-identical (SHA-256) to the build before this change. Re-checked after the 2D/3D split: the same
394 frames, plus 280 frames (f50..f14000) of `docs/examples/disc1_to_first_battle.txt` (on a copy of a
school 3F save), are byte-identical to the build before it.

**2D over 3D (16:9, second pass).** Side by side with the 4:3 frames, and `personarm_sdl --screenshot`
at f6700, f10500 and f17000:

| scene | frames | result |
|---|---|---|
| shrine dialogue | f6700 | box, border lines, name and text 4:3 and centred; the two characters keep their place next to their shadows |
| ceremony | f10500 | the old man's portrait and the box centred at 4:3; attendees at the sides are 3D-widened as before |
| Kismet floor, Maya's introduction | f13500 | portrait and box centred, 4:3 |
| editor's office, Mizuno | f16500-18000 | portrait and box centred, 4:3 |
| first battles | f4700, f12600-13800 (battle script) | message box centred at 4:3; party and demon sprites keep their shape and place; the panorama wall stays full width |

### Squeezed text: same width everywhere, no lost columns (fix/ws-text-jitter)

Squeezing works on whole pixels (`Widescreen2D::SqueezeX`), and two things made text look wrong:

- **Width by place (jitter).** Each edge was squeezed on its own, so a glyph's drawn width depended on
  where it was: a 5-px glyph was 3 or 4 px, a 17-px one 12 or 13, and a piece across the squeeze centre
  lost a pixel (truncation toward the centre). Text that moved changed shape from frame to frame.
  Now X rounds down (no narrower piece across the centre), and textured HUD 2D (text, icons, portraits)
  keeps its width: its leftmost vertex is squeezed and the others keep their offsets, scaled and
  rounded, so a glyph is always drawn the same width with the same texel columns. Untextured 2D (box
  fills, lines) and scene sprites still squeeze each vertex, so touching pieces leave no gap. The
  command log records the choice (bit 16 of the squeeze entry), so interpolated pictures match.
- **Lost columns at 1x.** A 12-px dialogue glyph drawn 9 px wide by nearest sampling lost 3 of its 12
  texel columns: kanji strokes vanished (寂, 背, 無 in the shrine dialogue). At 1x a squeezed textured
  rectangle now box-filters: each pixel draws every texel column it covers (as the hardware would:
  transparent texels leave the background) and averages them by overlap (`Ps1Gpu::PlotSqueezed`).
  Every stroke stays, a little softer. At 2x or more each texel already gets at least one fine pixel
  (16:9 and 21:9), so the scaled raster and the GPU renderer keep nearest sampling. Textured polygons
  (portraits, some icons) keep nearest sampling at 1x.

Measured on squeezed textured HUD primitives (count drawn at a width other than the usual one for the
same texture and source width), 16:9, live classification (the same in software and GPU renderers):

| run | before | after |
|---|---|---|
| EP JP `disc1_new_game_to_field.txt`, f0-19700 (84 599 HUD primitives) | 21 | 2 (two 15-px quads, likely scene sprites anchored at x 160, which this count takes for HUD) |
| IS JP corridor state, walking and turning, 1000 frames (19 089) | 4 315 (location label glyphs 5 px -> 3/4, 6 -> 4/5) | 236 (rotating quads: rotation changes their shape) |
| same, `personarm_sdl --renderer gpu --resolution-scale 4 --interp 120` | 4 315 | 236 |
| scene sprites, EP run (167 310) | 31 725 | 6 598 (rounding down: no piece across the anchor drawn narrower) |

Without `--widescreen` the 394 frames of the EP run are byte-identical to the build before. With
interpolation at 120 Hz (GPU 4x) the HUD label is pixel-identical between real and synthesized presents.

**16:9.** 253 of 394 frames differ from 4:3, all from f6250 on; the 141 identical ones are the 2D/FMV
part before f6181 plus black transitions (f9000-9100, f12100-12300, f16000-16100) and the main menu
(f19350-19600).

| scene | frames | result |
|---|---|---|
| shrine | f6700, f6950, f7300-8300 | good: more trees, the stone lantern and the shrine's right side come in at the edges; characters keep their shape |
| ceremony | f9500-11500 | good: banners and attendees at the sides are drawn; no pop-in seen |
| Kismet floors | f12500-15500 | good: boxes and a door at the left, a character at the right edge that the 4:3 view did not show |
| editor's office | f18800-19050 | good: filing cabinets and a plant at the left; at the right the room ends and the black void around the room set is visible |
| main menu | f19450 (SDL screenshot) | good: 2D-only, presented 4:3 with bars |
| title | f1500 (SDL, 21:9) | good: 4:3 with bars |
| 21:9 | f6700, f10500, f12500, f18950 | works the same; more void at the room edges, 2D stretched more |

**Culling / clipping.** No geometry popping at the new edges was seen in the sampled frames: objects
that were off screen in 4:3 are drawn at 16:9 and 21:9. The game appears to cull on the projected
screen coordinates (which the hack already compresses), not on a view-space frustum. This was checked
on stills every 50 frames, not frame by frame while walking.

### With PGXP

`--pgxp` ([PGXP.md](PGXP.md)) works together with widescreen: the GTE widens X before OFX is added, so
the precise positions it keeps are already widened; 3D is never squeezed, and squeezed 2D never takes
precise positions.

## Known issues

1. **2D classification is a heuristic.** It relies on the game's stream order (backgrounds first, 3D
   with sprites interleaved, then the HUD after a state or upload command). A HUD texture first seen
   right after a 3D primitive is a scene sprite (right shape, wrong place) until the stream disagrees
   for 8 frames; a scene sprite drawn after a texpage command would be pulled toward the centre; a
   drawing area (E3h / E4h) sent again mid-frame would make the HUD after it count as background
   (stretched). Characters without a shadow fan (or whose fan is more than 16 px to the side) are
   anchored on their first piece: right shape, but a few px off their place if that piece is not
   central. Two characters closer than 16 px are squeezed as one when they share a palette pair (identical NPCs) or the second one's shadow is drawn after its sprites. At 1x squeezed text is box-filtered: every stroke stays, a little
   softer than at 4:3; squeezed textured polygons (portraits) still drop a texel column in four at 1x.
   **Overlay rule (fix/widescreen-2).** Untextured 2D drawn right after a screen-anchored layer, with
   no state command in between, is stretched with it: a HUD box drawn directly after a fade would be
   stretched too (not seen). A HUD element that slides in from the screen edge is stretched while it
   touches the edge and squeezed once it leaves it (a jump of up to 40 px), unless its texture (texpage +
   CLUT) was already drawn as HUD: then it stays HUD at the edge (fix/hud-compass). Seen on the dungeon
   compass: the letter the compass turned to the right edge (often `W`) was stretched there, up to 76 px
   from the ring's centre instead of 37, and jumped 38 px when it left the edge. IS school 1F, turning
   with L1/R1/L2/R2, 16:9: max letter jump between presents 38 px before, 3.5 px after (the others 3 px). A
   texture never seen as HUD (the first frame of a new compass) is still stretched while it touches the edge.
   **Checked (16:9, JP disc 1):** school 3F corridor walking and running (arms stay on the body, the
   darkening vignette now covers the sides), Kismet office NPCs and Maya's portrait (f13150-13400),
   Mizuno / Maya dialogue (f17350-17550, classification identical in every frame), the Kismet floor
   wipe (f12370-12420), the first battles, and with the map tour (docs/MAP_TOUR.md, branch
   feat/map-tour) the areas it flagged for the "square of shadows": 154 (white flash), 58 (blue tint),
   142 and 148 (fades), 66 and 125 (dark rooms) now have no seam at the 4:3 edges; 19, 22, 55, 84 and
   103 (dark side bands) are room geometry ending at the set's edge (item 2), unchanged. No 4:3
   fallback was logged on these runs. The classroom event animation (bug report "rooms break during
   animations") was not reached by any script and is not verified.
   **GPU renderer:** with `--renderer gpu` scattered pixels change every other frame, at 4:3 too (same
   on main); this is not a widescreen issue and is not fixed here.
2. **Room edges.** Rooms are built for a 4:3 camera; at the sides the black void outside the set
   shows (office, f18950). Correct emulation of the wider view, but it looks unfinished on a TV.
   `video.widescreen_edges` `glow` softens it ("Room edges" above); it does not add scenery.
3. **Aspect switch delay.** The 4:3 / W:H choice uses "any projection in the last 30 frames": opening
   the main menu shows about half a second of stretched menu before it snaps to 4:3, and a 3D scene
   right after a 2D screen starts stretched for one frame or so... it switches as soon as the GTE
   projects.
4. **Dumps are anamorphic.** `--dump-dir` / `--dump-frames` PNGs stay 320 px wide; resize to W:H to
   view them. `--screenshot` (SDL) is the presented window and is correct.
5. **Not tested:** battle menus beyond the first two fights, the world map, other discs, the US disc,
   `--recomp`, `--interp` (now replays the logged squeezes: 2D stays 4:3 in interpolated pictures) and `--resolution-scale`
   combined with widescreen. 21:9 was not re-checked after the 2D/3D split.
6. **Game timing differs from 4:3.** In the battle script the 16:9 run's sprites are at other animation
   positions than the 4:3 run at the same frame (f4700): the wider projection changes what the game
   draws and so its timing. Not investigated.
