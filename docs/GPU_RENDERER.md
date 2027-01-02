# GPU renderer (`--renderer gpu`)

Status: ready to be the players' default on Windows (D3D12) and Linux (Vulkan); the build default is
still `software`, so a launcher or settings file picks it (`video.renderer`, [SETTINGS.md](SETTINGS.md)). The software GPU
(`src/rendering/ps1_gpu.*`) stays the emulation's source of truth; without the GPU renderer nothing
changes (byte-identical output). The GPU renderer is display only: it redraws the game's primitives at
s× on the host GPU, so high internal resolutions run at the cost of 1x. Code: `src/rendering/gpu_renderer.*`
(linked into `personarm_sdl` only).

```
personarm_sdl disc.cue --renderer gpu --resolution-scale 4      # 1-9, or auto
personarm_sdl disc.cue --renderer gpu --resolution-scale 4 --interp 120 --widescreen 16:9 --mods D
```

Settings file: `"video": {"renderer": "gpu", "resolution_scale": "auto"}`.

## API: SDL_gpu

SDL3's GPU API (D3D12 / Vulkan / Metal) over OpenGL 3.3:

- SDL3 is already the host dependency; SDL_gpu needs no GL loader and no second windowing path.
- Modern backends on every target (D3D12 on Windows, Metal on macOS, where GL is deprecated and stuck at 4.1).
- Explicit copy passes and command buffers fit the work: interleaved texture uploads, VRAM→VRAM copies
  and draws, all in order in one command buffer per picture.
- SDL 3.4's GPU renderer (`SDL_CreateGPURenderer`) shares the device and wraps an `SDL_GPUTexture` as an
  `SDL_Texture` (`SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER`): the zero-copy present path.

Shaders: SDL_gpu takes backend bytecode (DXBC/DXIL, SPIR-V, MSL), not source. One HLSL source per shader
(`kShaderVs`, `kShaderPs`, `kShaderDisplay` in `gpu_renderer.cpp`):

- Windows (D3D12): compiled at build time to DXBC SM5.1 by the Windows SDK's `fxc` (the same script, `-DFXC`),
  so a start does not wait for it (the 3DS renderer's pixel shader took about 18 s at every start). Without `fxc`
  CMake says so and the run compiles the HLSL with `d3dcompiler_47.dll` (shipped with Windows).
- Linux (Vulkan): compiled at build time to SPIR-V by `glslangValidator` (apt `glslang-tools`):
  `cmake/gpu_spirv.cmake` extracts the same strings and writes `build/generated/gpu_spirv/gpu_spirv.h`
  (never committed). Without the tool CMake says so and the GPU renderer is unavailable.

Without shaders or a GPU device the host logs `[gpu] renderer unavailable (...): software renderer` and
uses the software renderer. macOS (Metal) needs MSL: see [Metal](#metal).

## Present

With `--renderer gpu` the window gets SDL's GPU renderer (`SDL_CreateGPURenderer`) and `GpuRenderer`
creates its resources on that renderer's device. Each picture: the recorded work and the display pass
(display area of `hi` → `out`, 1x colour conversion) are submitted in one command buffer without a fence
wait; `out` is wrapped once as an `SDL_Texture` and drawn by `SDL_RenderTexture` like the software
picture (same 4:3 / widescreen / integer-scaling rect, linear filter). The renderer's own command buffer
is submitted later on the same queue, so it sees the finished picture.

Reads back to the CPU only when a picture is needed there: `--dump-dir` frames (fence wait + copy).
`--screenshot` uses `SDL_RenderReadPixels` (the presented window, as before). Texture dumps
(`--texture-dump`) come from the 1x VRAM and need nothing. If the window renderer is not a GPU renderer
(device creation failed there) the renderer makes its own device and reads every picture back, as the
prototype did (`[gpu] renderer: ... readback present`).

## Resources

| Resource | Format | Size | Role |
|---|---|---|---|
| `vram1x` | R16_UNORM | 1024×512 | copy of the 1x VRAM: every texel and CLUT lookup reads it (`Load`, exact 16-bit) |
| `hi` | RGBA8 | 1024s×512s | the scaled VRAM: render target; 5-bit channels as c5 << 3, mask bit in alpha |
| `tmp` | RGBA8 | 1024s×512s | staging for overlapping 80h copies; destination copy for mask-checked B/2+F/2 |
| `out` | RGBA8 | (w·s)×(h·s) | display area converted with the 1x formula (c5 << 3); presented directly |
| `hi2`, `snap0/1`, `vram1x2` | RGBA8, R16 | as `hi`, `vram1x` | `--interp` only: replay target, the scaled pictures of the last two game frames |
| HD images | RGBA8 | as the PNG | `--mods` only: one per replaced upload, created on first use |

Memory at 4x: 64 MB (interp: +100 MB); at 9x: 340 MB (interp: +510 MB). 9216×4608 is under the 16384
texture limit of D3D12/Vulkan.

## Primitive mapping

`Ps1Gpu` calls `GpuDrawListener::OnGp0` with every complete GP0 packet before it executes, `OnVramWrite`
after every non-raster write, `OnLine` for every line segment it draws and `OnSqueeze` when widescreen
squeezes a 2D primitive. The renderer parses packets exactly as `Ps1Gpu` does; a polygon or rectangle is
kept pending until the next callback (so a squeeze can still move it), then appended; consecutive
primitives with the same pipeline, scissor and HD image become one draw call.

- **Vertices**: signed 11-bit + drawing offset (E5h), times s. Polygons are shifted by +0.5 target pixel:
  the software samples at integer coordinates, the GPU at pixel centres. With the D3D top-left rule this
  reproduces `DrawTriangle`'s coverage. Quads are (v0,v1,v2)+(v1,v2,v3); triangles over 1023×511 are dropped.
- **Rectangles**: a quad from (x·s, y·s) to ((x+w)·s, (y+h)·s), no shift. UV corners u0 and u0+w
  (flipped: u0+1 and u0+1−w), so fine pixel dx samples u0 + (dx+0.5)/s, as `DrawRectangle`. Never dithered.
- **Lines and polylines**: each segment (`OnLine`, after the drawing offset and the widescreen squeeze) is a
  parallelogram one 1x pixel thick across its minor axis, through the end pixels' centres and extended half
  a pixel past both ends along the major axis: the pixels the 1x DDA plots, with fine edges at s× (the
  software scaled raster draws s×s blocks). Gouraud colours interpolate along it; dithering, semi-transparency
  and the mask bits as polygons.
- **Polygon UV and gouraud colour**: not the fp32 interpolation. Each vertex carries the triangle's three
  fine vertices, colours and UVs; the shader computes the barycentric weights of its fine pixel in integers
  and `DrawTriangle`'s nearest-rounded lerp exactly (a float estimate corrected by the remainder, which fits
  32 bits when the products do not), UV in 1/(256 s) texels with the half-texel shift as the scaled pass.
  Fine samples land on, or within fp32 noise of, texel and colour-step boundaries; the fp32 interpolation
  rounded them either way depending on where the primitive sits, so single pixels differed between the two
  display buffers and toggled every other frame (a 1/512 tie bias fixed the exact ties only).
- **UV** (rectangles, lines): interpolated as float texel coordinates and floored in the shader (their fine
  samples never land on a boundary). Then, for all primitives, texture window, page, 4/8/15-bit decode and
  CLUT lookup on `vram1x`, as `FetchTexel`.
  Texel 0000h discards. Modulation `(t5 * c8) >> 4`, raw `t5 << 3`.
- **UV limits** (scale > 1, polygons, both renderers): the floored texel is clamped to the range the 1x
  raster can sample (`Ps1Gpu::UvLimits`: the vertex UV range less one pixel's worth of texels at the end
  the UV grows toward). Without it the fine samples of a sprite's or glyph's last 1x row reached its far UV
  and drew the next sprite cell's row: a thin line under feet and letters (the compass `N`), cell outlines,
  dark seams between floor tiles. 1x is unchanged.
- **Dithering**: the 4×4 table indexed by (pixel / s + pixel % s) & 3, applied in the 8-bit domain before `>> 3`:
  each s×s block's corner gets the 1x value, the rest a pattern s times finer. Indexed by pixel / s alone the
  pattern was s×s blocks, a coarse grid fixed to the screen that floors, characters and glass slid under (shimmer
  while walking at Auto scale). The software renderer's scaled pass does the same.
- **Semi-transparency**: fixed-function blending on c5 << 3 values (exact in 8 bits): B/2+F/2 = `ONE, CONSTANT(0.5)` with
  the shader halving F; B+F = `ONE, ONE`; B−F = reverse subtract; B+F/4 = `ONE, ONE` with the shader
  writing `c5 >> 2`. Untextured semi primitives blend all pixels. Textured ones are drawn twice: opaque
  pipeline keeping texels with bit 15 clear, then the blend pipeline keeping texels with bit 15 set.
  Channels are stored as c5 << 3, so every blend is exact in 8 bits and B/2+F/2 floors as the software
  (stored as c5/31 it rounded odd sums up, depending on the destination).
- **Mask bit**: the set bit (E6h.0) and texel bit 15 go to alpha. The check bit (E6h.1) is a test on the
  destination's alpha, done by blending instead of a stencil plane (no second copy of the mask bit to keep
  in sync through uploads, copies and blits): five more pipelines with source factor
  `ONE_MINUS_DST_ALPHA` and destination factor `DST_ALPHA` (opaque) or `ONE` (B+F, B−F, B+F/4), alpha the
  same way, so a pixel whose mask bit is set keeps colour and mask. B/2+F/2 cannot be written that way
  (it needs 0.5 + 0.5·dst_alpha); a mask-checked B/2+F/2 primitive first copies its rect of `hi` to `tmp`
  and blends in the shader with the exact software formula `(B + F) >> 1`.
- **Draw area**: scissor rect (x1·s, y1·s)–((x2+1)·s, (y2+1)·s).

Nothing falls back to the software rasterizer any more. 24bpp display (FMV) is presented by the software
path at 1x; the GPU work is still flushed. With `video.fmv_quality` `enhanced` (the default) that 1x movie
picture is replaced, for display only, by the float decode of [MOVIES.md](MOVIES.md), upscaled on the CPU,
the same with either renderer.

## VRAM coherence

Same semantics as the software scaled mirror (`Ps1Gpu::SetResolutionScale`):

- **CPU uploads, fills, TIM loads, FMV** (`OnVramWrite`, i.e. wherever `UpscaleRect` runs): the rect is
  copied from the 1x VRAM into a staging buffer, uploaded to `vram1x`, then nearest-upscaled into `hi`.
- **Textures sampled after a draw** (render-to-texture, the game drawing into a page it samples): a
  32×32-block dirty grid tracks 1x VRAM written by the 1x rasterizer and by 80h copies. Before a textured
  primitive, the dirty blocks under its texture rect (UV bounding box, whole page with a texture window)
  and its CLUT row are re-uploaded to `vram1x` from the 1x VRAM at that moment. Textures therefore always
  come from the 1x VRAM, exactly as the scaled mirror.
- **80h VRAM→VRAM**: copies the scaled pixels (`hi` → `tmp` → `hi`), keeping render-to-texture detail.
  Copies crossing the VRAM edge are clipped there (the CPU path wraps).
- **GPUREAD, 1x reads**: untouched, the CPU VRAM answers them.

All operations are recorded in order (upload, copy pass, draw) and run in one command buffer per
presented picture. Upload and vertex buffers are cycled (`cycle = true`), so a new picture never waits for
the GPU to finish the previous one.

## Scale up to 9x (4K TVs)

`--resolution-scale 1-9` (240 × 9 = 2160 lines) and `auto`, which picks enough lines and columns for the
desktop: max(ceil(height / 240), ceil(height × W / H / 320)), at most 9 (4:3: 2160p → 9, 1440p → 6, 1080p → 5;
16:9: 1440p → 8, 1080p → 6); the settings file takes the same (`"resolution_scale": 9` or
`"auto"`). The software renderer keeps 1-4 (larger values fall back with a warning). The CPU cost does not
depend on s; the GPU cost is fill rate (about 81× the 1x pixels at 9x).

Widescreen stretches the 320-px frame to the W:H width, so `auto` counted lines only gave too few columns:
at 1080p 16:9, 5x drew 1600 columns stretched to 1920 (a non-integer magnification of nearest-sampled
texels, whose widths then vary across the screen as they move). Against a 9x reference filtered to the
window (Seven Sisters lockers, PGXP, 120 fps), 6x has 23% less error and 18% less error that changes from
picture to picture than 5x.

**Fine textures still shimmer** (lockers' dotted sides, brick floors, the blue mats): the PS1 samples one
texel per pixel with no filtering or mipmaps, so a texture with more texels than the surface has pixels
aliases as it moves; at 1x it is coarse noise, at any scale a fine one. Nothing renders it away short of
supersampling: a scale above `auto` (9 at 1080p: 2× the lines, the window's linear filter averaging them)
steadies it further. Native, not a renderer bug.

## Widescreen

`--widescreen 16:9` ([WIDESCREEN.md](WIDESCREEN.md)) works the same on the GPU path. The GTE hack is
emulation-side, so 3D needs nothing; the 2D/3D classification (`Widescreen2D`) runs in the software
rasterizer, which squeezes 2D primitives drawn over 3D: it reports the squeezed X coordinates through
`OnSqueeze` (polygons: per vertex; rectangles: left/right edge, UVs unchanged so the texture is squeezed
with it) and the line endpoints through `OnLine`, so 2D over 3D keeps 4:3 on the GPU too. The presenter
uses the same 4:3 / W:H rect.

Scene sprites (a character's body, arms and head, each its own primitive) are drawn at the unrounded squeezed X
(`cx + (x - cx) * num / den`, rounded to fine pixels), not at the whole 1x pixels the software rasterizer needs:
each piece rounded on its own put its texels up to 0.75 px off its neighbours', and at s× an arm showed a gap to
the body (EP office, Maya, 6x 16:9: every character group 0.5-0.75 px apart before, under 1/12 px after). HUD
squeezes (text, icons) keep the rounded positions. Software output and GPU 1x are unchanged.

## PGXP (`--pgxp`)

At 2x or more, GTE-projected polygons can be drawn at the GTE's sub-pixel positions with clip w = SZ3
(perspective-correct UV and colour) instead of the exact integer lerp; everything else is drawn as above.
See [PGXP.md](PGXP.md).

## Texture filtering (`--texture-filter`)

One cut-out is drawn 2 texels larger, known by its content (`Ps1Gpu::GrowsCutout`): the round top of the gears in an EP
battle ends 1.5 texels inside the teeth, and the black behind showed as a ring around it (at 1x too).

`video.texture_filter` `smooth` / `smooth_mip`, at 2x or more: textured 3D polygons (the projection tracker's
`Is3D`; a replay GPU uses the command log's 3D tags) get `GpuDrawListener::OnTextureFilter`, which sets
`kFilter` (+ `kFilterMip`) in the vertex flags. The pixel shader then samples four texels around the texel
coordinate (texel centres on integers, from the exact integer UV or the perspective-correct one), each fetched
exactly as a nearest sample: texel limits (`UvLimits`, so nothing bleeds in from the next cell of the page),
8-bit wrap, texture window, CLUT. Transparent texels (`0000h`) are left out of the weights and the pixel is
discarded when they weigh half or more (alpha test at 0.5); texels with and without bit 15 are accumulated
apart and only the heavier class is used, so the opaque / semi-transparent passes stay separated and neither
colour leaks into the other. `kFilterMip` averages up to 4 x 4 such samples over the pixel's footprint (the UV
screen derivatives, `ddx` / `ddy`) where one fine pixel covers more than a texel. The colour keeps its
fraction (5-bit << 3) through modulation; dither, blending and the mask bit are unchanged. Rectangles, squeezed
2D, untagged polygons (sprites, text, HUD) and HD replacements stay nearest. The software renderer's scaled
pass does the same (`Ps1Gpu::FilteredTexel`, gradient from the edge functions). 1x is never filtered.

## True colour (`--true-color`)

`video.true_color`, GPU renderer at 2x or more: every primitive gets `kTrue`; the pixel shader writes its 8-bit
colour (texel 5-bit << 3 times the vertex colour / 128, or the vertex colour) unfloored and without dithering,
and blends semi-transparency at that precision (B/2+F/2 and B+F/4 by halving / quartering in float, the
mask-checked B/2+F/2 from the destination copy); the display pass shows all 8 bits instead of `>> 3`. Uploads,
copies and the mask bit (alpha) are as before; the 1x VRAM the game sees is unchanged. Turning dithering off
alone left 15-bit banding; kept at 8 bits there is none. shortcut: GPU renderer only (the software scaled VRAM
is 15-bit); a 32-bit scaled mirror would be needed there.

## Frame interpolation (`--interp 120`, `fps_target` 120)

The interpolator (`rendering/frame_interp.h`) matches the GP0 packets of the last two game frames and
replays the latest segment (the packets drawn between the two flips) with lerped vertices on a scratch
`Ps1Gpu` that starts from the 1x VRAM of the previous flip, the state that segment was drawn over. Both
frames are taken at their flip (`Ps1Gpu::GetFlipVram`), not after the emulated frame, when the next
segment may already have drawn. So an unmoved replay is the latest frame exactly: a still scene gives
identical pictures, and a blended or partly covered primitive is not drawn twice. On the GPU path, at any
resolution scale:

- each logged flip (`GpuDrawListener::OnFlip`, during emulation) snapshots `hi` into `snap0`/`snap1`
  alternately (one texture copy), so the scaled pictures of the last two game frames stay on the GPU;
- a synthesized picture (0 < t < 1, pair usable): `BeginReplay` copies the older snapshot to `hi2`,
  attaches the renderer to the scratch GPU and switches recording to `hi2` / `vram1x2` (own dirty grid,
  all dirty: textures upload lazily from the scratch's 1x VRAM); the scratch's `SetVram` only marks
  `vram1x2` stale (`hi2` already holds that VRAM at s×); the replayed packets draw at s×; `EndReplay`
  detaches and switches back;
- t ≤ 0 presents the older snapshot, t ≥ 1 or an unusable pair the newer one (an unusable pair has
  nothing to show in between, so holding the older one would only add latency), each with its display
  area. A picture is never older than the one before it.

The scratch still rasterizes at 1x on the CPU (the interpolator's existing cost, about 3 ms per
synthesized picture). The `--interp` restriction to scale 1 remains for the software renderer only.
`fps_target` 90 uses the same path (phases 0, 2/3, 1/3), and so does `fps_target` `"display"` at any rate:
present i of the schedule shows game time i × 60 / rate (`host::PresentPhases`, 144 Hz: 2.4 per frame, 5/12 of
a frame apart), or with vsync the game time of the picture's own vblank (`host::VsyncPacer`); both are in
[SETTINGS.md](SETTINGS.md). Measured windowed on a 144 Hz display (D3D12, IS corridor, gpu 1x): the
emulated frame plus one synthesized picture take about 8.5 ms, more than the 6.9 ms period, so the present
calls after an emulated frame come late (gaps 3.3 to 12 ms around a 6.94 ms mean); the phases stay exact.

Two things the replay needs from the command log (`Ps1Gpu::SetCommandLog`), for both renderers:

- **VRAM uploads.** The log used to leave A0h uploads out, assuming the end-of-frame VRAM holds every
  texture. The game reuses font glyph slots within a frame (upload a glyph, draw it, upload the next),
  so every glyph of a replay showed the last one uploaded: garbage text (`おおおお`, `00000000`) at 90 and
  120 fps. Uploads are now logged with their data words and replayed in order.
- **Widescreen squeezes.** The scratch GPU has no 2D/3D classifier (its projections are gone), so
  interpolated pictures drew 2D over 3D unsqueezed: the dialogue box alternated between 4:3 and stretched
  (flicker). The live decision (centre relative to the first vertex, factor) is logged as a GP0 NOP entry
  `[3, 00AB0000h, centre - x0 | kept width << 16, num | den << 12]` before the primitive and applied to its lerped vertices on
  replay (`Ps1Gpu::Squeeze`). Live rendering is unchanged.
- **Only 3D moves.** A polygon with 2 or more GTE vertices (the `Widescreen2D` rule; the engine tracks
  projections whenever `--interp` is on) is tagged `[1, 00D30000h]` before its packet (`[1, 00D30001h]`: a smoothed battle backdrop tile, docs/PGXP.md). Only tagged
  polygons are matched and lerped; sprites, portraits, text, windows, rectangles and lines are replayed
  exactly as in the latest frame. Lerping them paired wrong same-key partners and moved 2D by sub-frame
  amounts: portraits (often their lower half) and sprite limbs jittered at 120 fps, also in menus where
  nothing moves. Characters now move at the game's rate while the camera and scenery interpolate.
- **Sprites ride their shadow.** Drawn where they are in the latest frame, characters led the interpolated
  floor by up to a game frame (fields run at 30 fps: 3 of 4 pictures at 120) and slid back on every game
  frame: they jittered against the floor and their own shadow while the camera moved. A scene sprite
  (textured 2D right after 3D, the `Widescreen2D` rule) now keeps its shape but moves with the shadow fan
  under it (`FindFan`'s rule: newest fan near its X span, below its top; pieces without one follow their
  group's). Seven Sisters main entrance walking, 5x 16:9, a standing NPC against the floor beside her
  (std of the detrended relative position, 1x px): 60 fps 0.38; 120 fps 0.72 before, 0.40 after; with PGXP
  0.63 before, 0.51 after (the sprite still moves in whole 1x pixels while the PGXP floor moves sub-pixel).
- **The IS compass ring is HUD.** Drawn right after the floor, the dungeon compass ring passed for a scene
  sprite and rode a nearby shadow fan: it trembled by up to 5 px against its letters (drawn as in the latest
  frame) at 90/120 fps, at 4:3 and 16:9. A textured piece followed directly by an opaque untextured 2D polygon
  inside it (the player marker; the `Widescreen2D` rule) is HUD and drawn as in the latest frame. IS school
  1F, turning, 120 fps: ring jump between presents 5 px before, 0.5 px after (its own rotation).
- **Turned quads.** The battle floor's tiles come back with their corners in reverse order when the camera passes
  an axis. The tiles are mirrored copies of one texture, so each paired with the one across the disc and the floor
  folded into a bow tie for three pictures (EP gear arena: every 5 s, black where the floor was). A quad is now
  also matched with its corners reversed.
- **One shadow per character.** In widescreen the squeeze entry says which shadow the live picture placed a piece
  on; the replay uses it instead of looking for one per piece, which put a wing or a leg over a neighbour's shadow
  on that one and made it tremble.

Measured at 9x, 16:9, `--interp 120`, shrine dialogue: 13.5 ms per emulated frame for 2 presents
(unthrottled), presents every 6.8 ms on average.

## HD textures (`--mods`)

The texture hook (`rendering/vram_texture_hook.h`) tags the VRAM words of every upload; the CPU path
replaces each sampled texel whose upload has an HD PNG. On the GPU path, for a textured primitive the
renderer asks the hook for the upload under the centre of its UV box (`VramTextureHook::Replacement`); if it has an
HD image, that image becomes a GPU texture (uploaded once) and the primitive's vertices carry the upload
rect. The shader maps the texel to the upload (as `VramTextureHook::Texel`) and samples the HD image at the
interpolated sub-texel position (alpha < 0.5 = transparent, black kept opaque as 0421h). Texels outside the
upload rect keep the original. Limit: one upload per primitive (the CPU path decides per texel); a
primitive spanning two replaced uploads shows the texels of the other one unreplaced.

## Metal

SDL_gpu runs on Metal, but needs MSL. SPIRV-Cross (or SDL_shadercross) can turn the build's SPIR-V into
MSL the same way; not added, since there is no macOS build yet.

## Measured cost

Developer machine (Windows 11, D3D12), `docs/examples/disc1_new_game_to_field.txt`,
`--unthrottled --stats --hidden`, one run at a time. `wall_ms` = whole loop per emulated frame
(emulation, CPU 1x raster, GPU submission, present, plus about 1 ms of `--stats` hashing), averaged over
the second before the frame. Before = the prototype (readback every picture), after = direct present.

| | field f18900 before | after | dialogue f10020 before | after |
|---|---|---|---|---|
| software 1x | | 8.4 | | 7.6 |
| gpu 4x | 10.1 (gpu_ms 1.6) | 8.3 (gpu_ms 0.3) | 9.7 (1.5) | 7.3 (0.2) |
| gpu 9x (2880×2160) | 16.8 (gpu_ms 6.9) | 10.7 (gpu_ms 0.4) | 15.9 (6.0) | 7.5 (0.2) |

The GPU path now costs what software 1x costs, at any scale; the 9x f18900 sample includes an emulation
spike (`frame_ms` 9.5 vs 7.3 elsewhere). With `--hidden` the window renderer may skip its swapchain blit;
the scaled drawing and the display pass run either way. About 600 draw calls per field picture.

Accuracy: see [Checked frames](#checked-frames).

## Checked frames

Real disc 1 (JP), `--hidden --unthrottled --dump-dir`, GPU 4x against software 4x of the same build
(pixels that differ / differ by more than one 5-bit step). New game: `docs/examples/disc1_new_game_to_field.txt`;
battles: `docs/examples/disc1_to_first_battle.txt` on a copy of a school 3F card. Every frame was also
looked at.

| scene | frame | GPU vs software | notes |
|---|---|---|---|
| shrine dialogue | f6700 | 2.90% / 0.19% | single-pixel texel and polygon edges; the dialogue box's B/2+F/2 rounding; box border lines match |
| Kismet editor's office | f18900 | 0.83% / 0.18% | identical to the prototype's GPU picture |
| first battle (Slime tutorial) | f4700 | 0.23% / 0.05% | |
| second battle | f13000 | 0.44% / 0.07% | message box, party and demon sprites match |
| shrine, `--widescreen 16:9` | f6700 | 2.37% / 0.27% | dialogue box, name and text squeezed to 4:3 and centred as in software |
| office, `--interp 120` | f18890-18891, t = 0, .25, .5, .75 | 0.75-0.83% / 0.15% | GPU 1x against software 1x interpolation (the software one has no 4x); 4x pictures looked at |
| US shrine, `--widescreen 16:9` (US disc, `us_new_game_to_field.txt`) | f6800 | 2.56% / 0.27% | name, text, box and arrow inside the box, box centred at 4:3, as software (the v0.1.0 prototype had no squeeze on the GPU path) |
| Mizuno, `--widescreen 16:9` | f17000 | 3.37% / 0.55% | portrait and box at 4:3, as software |
| shrine, `--interp 120` / `90`, 4x | f6700-6701 | 0.71-0.77% from the live picture | text correct (was every glyph = the last uploaded one) |
| JP shrine / US shrine / Mizuno, `--interp 120` + 16:9, 4x | f6700, f6800, f17000 | 0.35-0.38% from the live 16:9 picture | box stays 4:3 in synthesized pictures; 9x checked at f6700 |
| office walking, `--interp 120` + 16:9 and `--interp 90`, 4x | f18900-18915, 32 / 24 presents | no picture far from both neighbours (flicker score 0.01 / 0) | |
| map tour areas 33, 35, 36, 37, 58 (`--sdl` states), live and replayed in both display buffers | f19451-19490 | 0% / 0% | every frame identical to software 4x; was 20k-95k pixels off by one step and 1-2 pixels differing between the buffers |
| shrine, `--mods` | f6700 | 6.7% / 3.9% | test pack (every dumped texture 4x with a red hatch): floor, walls, the shrine and Tatsuya's legs replaced as in software; his torso and the old woman stay original (one upload per primitive, see HD textures) |
| Linux, Vulkan (WSL2, Mesa lavapipe): JP shrine, JP office, US shrine; JP shrine and office `--interp 120` | f6700-6703, f18899-18901, f6799-6801 | 0% / 0% | byte-identical to software 4x on Linux and to D3D12 GPU 4x on Windows (default settings, new memory cards) |

Software 4x of this build against the build before: byte-identical (f6700, f18900, SHA-256), so the
software path is unchanged. Not exercised by these scenes: the mask-check pipelines (no mask-checked
primitive in the new-game script: the prototype's fallback log never reported one).

## Next steps

1. Metal shaders (above).
2. HD textures: split a primitive per replaced upload instead of one per primitive.
3. Widescreen without anamorphic 320-px frames: draw the wider view into extra `hi` columns (the GPU is
   not bound to the 1x VRAM layout), so the sides get full horizontal resolution.
