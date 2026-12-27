# The 3DS GPU in our runtime (design)

Milestone 3, first part, of docs/CTR_RUNTIME.md: our own runtime draws SMT IV's screens. A software PICA200 in
`src/ctr/gpu`, driven by the GSP service in `src/ctr/runtime/gsp.cpp`, shown by `personarm_ctr run`.

## How a frame gets to the screen

1. The game queues GX commands in GSP's shared memory and calls TriggerCmdReqQueue. `Runtime::GspRunQueue` takes
   them one by one: ProcessCommandList, MemoryFill, DisplayTransfer and TextureCopy go to `gpu::Pica`, then the
   interrupt each raises goes back in the shared queue (P3D, PSC0/1, PPF, DMA), as before.
2. `Pica::RunList` walks the command list (header: register, byte mask, extra words, consecutive flag; commands
   padded to 8 bytes), writes the internal registers and follows jumps to other buffers (0x23C/0x23D).
3. A draw (0x22E arrays, 0x22F elements, or immediate vertices sent through the fixed attribute registers with index
   0xF) loads each vertex's attributes, runs the vertex shader interpreter, maps the outputs to position, color and
   texture coordinates (0x50-0x56), assembles triangles (list, strip, fan), clips them to w > 0 and -w <= z <= 0,
   sets them on the window (viewport, sixteenth-pixel snap, the buffer's orientation bit 24 of 0x11E), culls them and
   fills them. Each pixel: perspective-correct color and coordinates, up to three textures (nearest or bilinear,
   four wrap modes, border color), six texture combiner stages with the buffer that lags a stage, alpha test, depth
   test and write (D16, D24, D24S8), blending (five equations, fifteen factors) and the color write mask, into the
   color buffer in guest memory (RGBA8, RGB8, RGB5A1, RGB565, RGBA4, 8x8 Morton tiles).
4. The game display-transfers the color buffer to a linear framebuffer (SMT IV: 480x400 RGB565 halved
   horizontally to 240x400 for the top screen, 240x320 as is for the bottom one) and points the screen at it,
   through SetBufferSwap or the framebuffer records in GSP's shared memory, which `GspRefresh` applies at each
   refresh. The screens' registers (0x1EF00400 top, 0x1EF00500 bottom: addresses A/B, left/right, format, stride,
   select) live in `Runtime::lcd`, also written by WriteHwRegs(WithMask).
5. `Runtime::Screen(n)` reads what a screen shows, upright (framebuffers are stored a column at a time, each from
   the bottom of the screen). `personarm_ctr run` shows both, top over bottom, in a 400x480 SDL window
   (`--window`, a build with `PRM_WITH_SDL3=ON`) or writes them to PNG (`--dump-frame N file.png`, repeatable).

Everything works on physical addresses through a `Host` callback, so the GPU has no tie to the runtime: the unit
tests (`tests/unit/test_ctr_gpu.cpp`) run it on 64 KiB of fake memory.

## What SMT IV's first screens use

Measured with `personarm_ctr run` on the library prepared with Zakuro's hints (600 frames, `gpu:` line):
immediate-mode quads only (no vertex arrays yet), textures RGBA4, IA8 and A8, one or two combiner stages, alpha
blending, fills of the color and depth buffers, display transfers with a 2x1 downscale. Frame 100 is "NOW
LOADING...", frames 300-600 the save data prompt on a fresh boot ("This will initialize the save data."), which
waits for A. `--press A 620` gets past it into fs:USER FormatSaveData (0x084C), not implemented yet (save data is
milestone 5 of the runtime), so the title screen itself is behind that.

Speed: about 8 ms per frame for these screens on the owner's PC (lists 6 ms, transfers 2 ms), enough for the
window at 60 Hz. The opening and the title menu are much heavier ("Speed" below).

## Textures of the opening and the title menu

The opening and the title menu add ETC1 and ETC1A4 textures (up to 512x512, in VRAM and the linear heap), RGB565,
two texture units, and mipmapped textures (read since "Mipmaps and the min filter" below). Their scrambled look (blocky noise, two half-height
copies side by side) came from one bug: `DecodeTexel` stepped 64 bytes per ETC1 8x8 tile (128 with alpha), twice
the real size (four 4x4 blocks of 8 bytes, 16 with alpha), so every texture wider than one tile read the wrong
tiles. Dumping each texture a draw reads as PNG is how it was found (now `--dump-textures`, "Texture packs" below).

## Speed

The title-menu run of docs/CTR_RUNTIME.md (2,400 frames, `--fixed-clock`, i5-12400F with 6 cores, 12 threads; the
summary's `time:` line splits host time into the game's code, the GPU and the rest):

| | time | frames/s | game code | GPU |
|---|---|---|---|---|
| before | 113.1 s | 21.2 | 3.8 s | 109.1 s (raster 97 s, display transfers 8 s) |
| after | 21.4-22.2 s | 108-112 | 3.8 s | 17.4-18.1 s |

Every change was checked by dumping frames 200, 500, 700, 900, 1100, 1300, 1400, 1700, 2000 and 2399 with the old
and the new build and comparing the PNGs byte for byte: all the same.

- **Decoded textures are kept.** `Sample` used to decode every texel it read (four per bilinear sample, a whole ETC1
  block each). Now `Bind` decodes a texture once into 0xAABBGGRR and keeps it, keyed by address, size and format,
  with a copy of its bytes: its first use in each command list compares the bytes again (the CPU, DMA and the other
  engines write memory only between lists), and a draw whose color or depth buffer overlaps it makes the next use
  compare too.
- **Rows, not the bounding box.** The edge functions are stepped along each row, which ends where the triangle does
  (a triangle covers one run per row), instead of testing every pixel of the bounding box (2.0 billion tests for 0.8
  billion pixels).
- **Threads.** A triangle of 1,024 pixels of bounding box or more is drawn in bands of 4 rows that the threads (the
  host's, at most 8) take as they get free; display transfers split their rows the same way, and a draw of 32
  vertices or more shades them on all threads before assembling them in order. Each pixel has one owner, which draws
  it in the triangles' order, so the picture does not depend on the threads.
- **The vertex shader** keeps its call stack in a fixed array instead of a heap vector: it runs 3.3 million times
  in the run, about 110 instructions each.
- Smaller things: the combiners read their inputs through pointers instead of copies; the perspective weights are
  computed once per pixel instead of once per attribute (the same float operations, so the same results); the vertex
  color, depth and destination pixel are worked out only when something uses them; the pixel formats and tile
  offsets are inline (`pica.h`); the wrap modes skip divisions for power-of-two sizes.

Where the time goes now: the pixel loop, at about 100 ns per pixel on one thread (bilinear sampling, the generic
combiner and blend code, perspective divisions), and 4x from the threads on this 6-core PC. The heaviest scene is
the title menu (frames 1300-1500): the game draws about 1.46 million pixels per picture there (5x overdraw, mostly
blended), 30 pictures a second, which costs 17-18 ms per frame, just under 60 Hz; the opening runs at 1-5 ms per
frame and the Load screen at 13 ms. With `--window` the first 900 frames run at 59.7 frames a second and the first
1,500 at 57.5. Faster from here: combiner and blend paths for the setups the game uses, SIMD, or a GPU API backend.

`--window` paces the frames itself at the console's 59.83 Hz (SDL_DelayPrecise) instead of the display's vsync,
which would run the game too fast on a display faster than 60 Hz.

**Where it stands in the story scenes** (owner's PC, a 400-frame stretch of each, headless, all threads):

| scene | GPU per frame | pixels per frame |
|---|---|---|
| title menu (frames 1300-1700) | about 22 ms (45 ms per picture, 30 pictures a second) | 0.6 million, mostly lit sprites |
| the opening dream (3000-3400) | about 72 ms | 1.4 million (clouds, 15x overdraw) |
| burning Tokyo (10400-10800) | about 59 ms | |
| the capital (29000-29400) | about 60 ms | |

The pixel loop costs about 150-200 ns per pixel on one thread (bilinear sampling, the generic combiners and blending,
per-pixel fragment lighting for the lit sprites) and scales about 4.7x on the 6 cores. 60 frames a second in these
scenes needs 4-5x more, which software alone will not give: hence the host GPU renderer below.

Since then: fragment lighting is worked out only for draws whose combiners read it (the title menu leaves it on for
draws that never do), a flat triangle's normal once, and a spotlight's half vector only for the lights that have one
(title menu GPU time about halved, same pictures).

**Frame skipping.** A window running behind the console's time skips pictures: their draws and their transfer to
the screen (`Pica::skip_picture`, asked at each picture's transfer), drawing one at least each 100 ms. The game and its
sound keep their speed, which a software GPU at 15-25 pictures a second could not (the sound broke up as the game ran
slower than real time); only a stall of a quarter second gives up catching up. The summary line counts the pictures
skipped. Headless runs and frame dumps never skip. The title, 1,500 frames with an offscreen window: 59.8 frames a
second (was 21.5), 1,757 pictures skipped; the offscreen driver's own drawing costs about 15 ms a frame, more than a
real window's, so a real window skips fewer. The screens are double-buffered, so the buffer a skipped picture was
meant for holds an older picture (or none yet): the screen refuses the swap to it (`Pica::TakeSkipped`) and keeps the
one it shows. `--skip-pictures` skips every other picture headless, to test this with frame dumps.

Only the software renderer's window skips, after 3 late frames in a row, and never two pictures in a row: a third
refused swap in a row is let through to a buffer holding an older picture, which showed as the picture stepping back.
The GPU renderer's window never skips: SMT IV's field alternates frames of about 18 and 2 ms (a game at 30 pictures a
second), so the old rule, late after a single slow frame, skipped half of the pictures (2,639 skipped in a 2,800-frame run
with a hidden window) and held pictures up to 6 frames old. A late frame there just runs late. `PRM_CTR_PACING=1`
prints once a second where a window's time went (frames run, late, skipped, swaps refused and let through stale, ms
per frame in the game, drawing, presenting and waiting); a window's `--dump-frame` is the picture it shows.

## On the host GPU (`--renderer gpu`, the default)

`src/ctr/gpu/pica_gpu.{h,cpp}` (`PicaGpu`, a `gpu::Backend`) draws what the software rasterizer would, on the host GPU
through SDL_gpu (D3D12 on Windows with HLSL compiled at run time by d3dcompiler_47, Vulkan elsewhere with SPIR-V made
from the same HLSL at build time by glslangValidator, `cmake/gpu_spirv.cmake`). Device creation, shader compiling and
staging buffers are shared with Persona 2's GPU renderer (`src/rendering/gpu_device.{h,cpp}`). `personarm_ctr run`
picks it with `--renderer gpu|software` or settings.toml's `native_renderer` (gpu by default) and falls back to
software, with a line on stderr, when no device can be made; `--resolution N` (settings.toml's `resolution`, the
launcher's Internal resolution, 3 by default) is the internal resolution, 1-8 times the console's.

**What stays on the CPU:** command lists, vertex loading and the vertex shader (eight vertices at a time, below), primitive assembly, clipping, culling
and the sixteenth-pixel snap (all in `Pica`, which hands each triangle on in window coordinates), and texture decoding
(`Pica::Bind`'s decoded textures, uploaded once per decode, ETC1 and every other format included). **On the GPU:**
rasterizing, perspective-correct interpolation, the three texture units (nearest and bilinear with the software's
weights, the four wrap modes and border color, projected unit 0), the six combiner stages with the lagging buffer,
fragment lighting (the lookup tables as a 256x24 texture), fog, the alpha test, depth test and write (the software's
quantized depth through SV_Depth), blending (constant color included) and the write mask.

**One fragment shader for every state.** The combiner, texture, lighting and fog registers go in a constant buffer
(`FragState`, hashed, one copy per distinct state in a submission); pipelines are made per fixed-function state
(blend equations and factors, write mask, depth function and write, the target's format: `PipelineKey`), a handful
per scene (4-8), so nothing compiles mid-game after the first frames. Choosing inputs by selects rather than an array
indexed at run time made the shader six times faster.

**Buffers stay on the GPU.** Each color and depth buffer the game draws into is a GPU texture at the internal
resolution (`Surface`: address, size, format), in the buffer's own bit depth where the GPU has it (RGB565, RGB5A1,
RGBA4), so rounding and banding match the console's; unblended draws round down in the shader as the console does.
Memory fills of a whole buffer clear it on the GPU, and so do fills of a band of whole rows (through the scissor),
whose bytes memory then holds as the GPU does, so a transfer of just that band reads nothing back (SMT IV clears and
sends such a band, black, to the bottom screen under each movie picture: 1,036 readbacks in the movie after the name
before, 18 now); display transfers to a screen, texture copies and shrinking
transfers (SMT IV's bloom) are GPU copies; a buffer sampled as a texture is sampled there (render to texture). Guest
memory gets a buffer's bytes only when the CPU side reads them (`Backend::Sync`: frame dumps, a DMA, a fill of part of a
row, a texture copy the GPU does not do), and a buffer the CPU wrote is copied up before its next use. The window shows
the screens' GPU textures directly (`ScreenTexture`, on the window renderer's device), at the internal resolution.

**Correctness.** The same frames drawn both ways at 1x (`--fixed-clock`, the same input script, `--dump-frame`),
compared pixel by pixel: title mean difference 0.2/255 (max 17), opening dream 1.5-2.7, burning Tokyo 2.0 (max 49,
the fires' blending), the capital 0.2. What differs is rounding: blending into the 16-bit buffers rounds to nearest
on the GPU and truncates in software (a few levels after many layers of clouds). `unit_test_ctr_gpu_renderer` draws
test_ctr_gpu-style scenes both ways and compares the bytes, checks render to texture, two buffers sharing an address
(SMT IV's screens) with no readback, and the present path against `Runtime::Screen`; it skips its GPU part where no
device can be made.

**Speed** (owner's PC: i5-12400F, RTX 4070 Super; a 400-frame stretch, headless with `--fast-until`, ms per frame
including the game's code; the PC was in use, so a few ms either way):

| scene | software | GPU 1x | GPU 3x |
|---|---|---|---|
| title menu (frames 1300-1700) | 43 | 4.8 | 5.3 |
| the opening dream (3000-3400) | 66 | 4.8 | 7.1 |
| burning Tokyo (10400-10800) | 59 | 9-12 | 12.5 |
| the capital (29000-29400) | 11 | 2.7 | 2.5 |

A real window at 3x keeps 59.8 frames a second through the opening (3,400 frames, 52 pictures skipped while loading;
software skipped 970 in the same stretch). In burning Tokyo most of what was left was the CPU's vertex shader (below).

**The vertex shader, eight vertices at a time.** Burning Tokyo shades 14,000 distinct vertices a frame (27,700
indexed, about 16 draws), all through one uber-shader of about 98 instructions a vertex: a third of them flow control
(CALL, IFU, IFC, CALLC into skinning and lighting subroutines), then MOV, DP4, MUL. The interpreter decoded every
operand of every instruction for every vertex, about 15 ns an instruction, so the vertex path cost 50 million CPU
cycles a frame (summed over the threads). Now (`shader.cpp`):

- Each program is decoded once (`ShaderProgram::Load`, again only when the code or swizzles change): registers,
  swizzles, negation and write masks taken apart, in one register file (v, r, c, o in a row).
- `ShaderProgram::RunBatch` runs `kShaderLanes` (8) vertices together, each register component a row of lanes, so
  a swizzle picks rows and each decoded instruction does eight vertices' work with SSE (two rows of four). Flow
  control on uniforms (CALL, CALLU, IFU, JMPU, LOOP) is the same for every lane; an IFC or CALLC whose condition
  differs between lanes runs each side for the lanes that take it, writes masked, as a GPU does. Anything that would
  split the lanes for good (a JMPC or BREAKC that differs, END or LOOP inside a divided region, a bad instruction, too
  many steps) gives up, and those eight run one by one with `Run`: a shader has no side effects, so the result is the
  same. In the scenes below every batch ran together but 200 of 164,000 in the battle.
- The products keep the PICA's 0 * inf = 0, the dot products add left to right as before, SSE's max and min are the
  old `x > y ? x : y`: the outputs are the old interpreter's bit for bit (`unit_test_ctr_shader` runs 3,000 random
  programs, every opcode and field, special values and diverging lanes, against the old interpreter kept in the
  test; the frames below are byte for byte the same PNGs).
- `Draw` finds each attribute loader's memory once per draw instead of per vertex and attribute, and finds repeated
  indices with a flat table instead of a hash map.

CPU cycles spent loading and shading vertices (all threads, `QueryThreadCycleTime`, a 400-frame stretch at 1x, the
battle's 200 at 4x; the same frames dumped by both builds, identical):

| scene | vertices a frame | before, Mcycles a frame | after | |
|---|---|---|---|---|
| title menu (1300-1700) | 135 | 0.6 | 0.4 | |
| the opening dream (3000-3400) | 940 | 3.7-4.0 | 1.7-2.0 | 2x |
| burning Tokyo (10400-10800) | 14,100 | 50-51 | 19.2-19.7 | 2.6x |
| the first battle (2600-2800, 4x) | 6,550 | 26.5-26.8 | 9.7-10.1 | 2.7x |

The capital (29000-29400) draws no vertex arrays. At 4 GHz Tokyo's vertices went from about 12.5 ms of CPU time a
frame to 5, spread over the threads. Of what is left, 60% is `RunBatch` (about 100 cycles a decoded instruction for
eight vertices) and 40% loading attributes and moving them in and out of lanes. The first battle costs about the
same at 1x and 4x on the CPU side; what grows with the resolution is the GPU's work. Next: translate each program
to native code (x86-64 SSE, or C through libtcc as the recompiler does) so the per-instruction decoding and copies
go too, or run the vertex shader on the GPU.

Shortcuts, each marked in the code: the CPU reading or writing a buffer's bytes directly (not through GSP) is not
seen; depth buffers are never read back; a buffer drawn over in another shape keeps its own old picture there; a
texture copy's buffer is only as tall as the copy; a draw using the constant color both as a blend factor and as
constant alpha gets one of them; display transfers with cropping and texture uploads go through memory.

## Movies

SMT IV and IV: Apocalypse play their movies through `y2r:u`: each picture is converted to a 400x240 RGB8 tiled
texture (in a 512x256 one) in FCRAM, and the game draws it as one textured quad with **nearest** sampling, 1:1 on the
console. At an internal resolution of 4x that quad covers 1600x960 pixels, so each movie pixel became a 4x4 block.
`Runtime::Y2rRun` now tells Pica where it wrote a tiled picture (`Pica::MoviePicture`: address, format, size; the last
four addresses); a texture bound at that address, in that format and no smaller is marked (`BoundTexture::movie_w/h`)
and the GPU renderer samples it with `movie_filter` (`Movie` in the pixel shader): **sharp** Catmull-Rom over 4x4
texels (the default), **smooth** bilinear, **off** the game's own sampling. Both read only the picture's texels (the
rest of the texture is never written), so the edges stay clean. Nothing else is touched: subtitles and the bottom
screen are other textures, and the game's state and sound are the same bytes whatever the setting (Apocalypse's
opening, 900 frames, `--dump-audio` compared). The software renderer draws at 1x, where the quad is 1:1, so it has
nothing to enlarge.

Measured at 4x (`--hidden --scale 4` dumps; the mean step between neighbouring pixels of the top screen, inside the
4x4 cells against across them): off 0 / 6-14 (blocks), smooth and sharp 1.3-3.5 / 1.6-4.3 (ratio 1.1-1.2, no
blocks), on both titles' movies (IV: the movie after the name, the opening; Apocalypse: the opening, frames
276-812 with a save present). The shader costs 16 texel reads per movie pixel; the movies' GPU time stayed within the
run-to-run noise of a busy PC.

## Texture packs

HD texture packs in the format 3DS players already use (Citra's custom textures, as Azahar keeps them), so a pack
made for the game loads unchanged. `src/ctr/gpu/texture_pack.{h,cpp}`; the only hook in the rasterizer is
`Pica::replace_texture`, asked in `Bind` each time a texture is decoded anew.

- **Folder.** `personarm_ctr run ... --textures <dir>` reads `<dir>/<TITLEID>/` (or `<dir>` itself when that has no
  title folder), all subfolders included. Without the flag: `<data>/mods/<TITLEID>/textures`, the folder Classic
  reads (so one pack serves both engines; the launcher's **Open textures folder** makes it), else
  `<data>/load/textures` (`--data`; `./` without it). `texture_packs = false` in `settings.toml` (the launcher's
  **Use the texture pack**, also Classic's key) reads none. SMT IV USA is `00040000000E5C00` (the exheader's program
  id, 16 upper-case hex digits).
- **Names.** `tex1_<w>x<h>_<hash>_<format>[_mip<n>].png`; only `<hash>` (hex, any case) is used. `<format>` is the
  PICA texture format number (0 RGBA8 ... 13 ETC1A4, the same in both). Files with a second extension (`.norm.png`,
  normal maps) are skipped, and so are DDS and KTX (below).
- **pack.json** (optional): `options.use_new_hash`, `options.flip_png_files` (default true), and `textures`, a map
  from hash to a file name or a list of them, for one picture used under several hashes. Comments in it are not
  accepted (the emulator allows them).
- **Hash.** CityHash64 (v1.1). With `use_new_hash: true`: of the texture's bytes as stored, `w * h * bits / 8` from
  its address (level 0). A pack without `pack.json`, or with it false, uses the legacy hash: of the texture decoded to
  linear rows, row 0 the last row as stored (the row `t = 0` samples), each pixel as stored for RGBA8, RGB8, RGB5A1,
  RGB565 and RGBA4, and as RGBA8 bytes for the others (IA8, HILO8, I8, A8, IA4, I4, A4, ETC1, ETC1A4, decoded the
  same as `DecodeTexel`). Both match the emulator's `RasterizerCache::ComputeHash`.
- **Rows.** With `flip_png_files` (the default) a PNG's top row is the texture's last row in that order, which makes
  the PNGs look upright; false takes the PNG's rows as they are.
- **Sampling.** The replacement is drawn at its own size, any size: texture coordinates are fractions of the
  texture, so `Sample` reads the bigger picture with the original's coordinates, wrap modes and filter. Software:
  only level 0. GPU renderer: the replacement is uploaded at full size with every mip level, made on the GPU
  (`SDL_GenerateMipmapsForGPUTexture`, an `Op::kMips` after its upload), and the shader picks the level from the
  pixel's footprint (`ddx`/`ddy` of the texel coordinates; the state's `texl` marks a replacement, the game's own
  textures follow its mip registers, "Mipmaps and the min filter" below), then filters within it as the software does. `_mip1` and
  later files are found but not read.
- **Off the main thread.** The first `Find` of a texture queues its PNG for the pack's worker thread and returns a
  `Pica::Replacement` whose `ready` is false; `Bind` draws the original until the worker has filled `texels`, `w`, `h`
  and set `ready` (release / acquire), then the replacement from the next bind on. A PNG that cannot be read stays
  not ready (the original, a line on stderr) and is not tried again. The game never waits for a PNG: in the run
  below the slowest frame is the same with and without a pack.
- **Cache.** A replacement belongs to the decoded copy of its texture: when the texture's bytes change it is decoded,
  hashed and looked up again, so a texture the game rewrites shows its own picture or another replacement. On the GPU
  renderer a ready replacement's `BoundTexture::id` has bit 63 (`kReplaced`) set, so it is another entry of the
  texture cache than the original drawn before it, and a rewrite (new decode, new id) drops both. The cache keeps
  1 GiB of textures (`PicaGpu::texture_budget`, the mips counted); over it the least recently drawn go first, never
  those of the last submission (`Evict` in texture_pack.cpp, unit tested), besides the old rule (over 512 textures,
  those not drawn for 600 submissions). Decoded PNGs stay in memory for the run (no CPU-side budget yet).
- **DDS / KTX** are skipped: a pack must ship PNGs.
- **Making a pack.** `dump_textures = true` in `settings.toml` (the launcher's **Dump textures**) is
  `--dump-textures <data>/dump/textures`. `--dump-textures <dir>` writes each texture the game draws, once per hash, as
  `<dir>/<TITLEID>/tex1_<w>x<h>_<hash>_<format>_mip0.png` with the new hash, and a `pack.json` template (new hash,
  flipped PNGs). Repaint the PNGs at any size, keep the ones changed, and put the folder in `load/textures`. With a
  legacy pack loaded at the same time, dumps use the legacy hash, to add to it.

## Shadows and cube maps

Texture unit 0's other types (`GPUREG_TEXUNIT0_PARAM` bits 28-30) are drawn by both renderers, as Azahar draws them
(GPL, THIRD_PARTY_NOTICES.md):

- **Shadow passes** (fragment operation mode 3, `0x100` bits 0-1): each pixel keeps the nearest depth (24 bits, top
  byte first) and the lowest density (the combiners' green, attenuated by `GPUREG_SHADOW` 0x130) in the color buffer's
  4 bytes (`ShadowWrite`). Nothing else of the pixel stage runs. The GPU renderer has no read-modify-write of a
  24-bit depth in a color buffer, so it hands these triangles to the software rasterizer, which writes memory: the
  buffer is read back first if the GPU holds it newer, and marked out of date on the GPU after.
- **Shadow textures** (type 2): the coordinates over set 0's w unless `GPUREG_TEXUNIT0_SHADOW` (0x8B) bit 0 says
  orthographic; the fragment's depth is |w| less twice the bias (bits 1-23). Each texel gives its density where its
  depth is at least the fragment's, else 0 (`ShadowTest`), filtered bilinearly whatever the filter says, lit off a
  texture clamped to the border.
- **Cube maps** (type 1, shadow cubes type 4): (s, t, w of set 0) picks the face and the coordinates on it
  (`CubeFace`); faces 1-5 take the low 22 bits of their address from 0x86-0x8A and the rest from the first face's.
  `Bind` decodes the six faces into one picture, stacked from +x down, which the GPU renderer uploads as it is.
- **Disabled** (type 5): the unit reads black and clear.

Measured on the map tour (159 field areas, the frames drawn): of 357,260 draws, 38,134 sample a shadow texture and
15,804 are shadow passes; 972 use projected coordinates (drawn before), none a cube map. 72,031 ask for a
minification filter or mipmaps (next section). No draw uses stencil, logic ops, gas, procedural textures or fragment
lighting's shadow or bump terms.

## Mipmaps and the min filter

Both renderers read a texture's mip levels and its minification filter (3dbrew, `GPUREG_TEXUNITi_PARAM` and
`GPUREG_TEXUNITi_LOD`; sampled with OpenGL's rules, as Azahar's host renderers set their samplers):

- **Levels.** `GPUREG_TEXUNITi_LOD` (0x84, 0x94, 0x9C): bias in bits 0-12 (signed, 8 fraction bits), max level in
  16-19, min level in 24-27. The levels follow the first in memory, each half as wide and high, down to 8x8 (the
  tiles); a cube map's faces each have their own (`TextureLevels`, `TextureLevelOffset`). `Bind` decodes them all,
  one after the other, the six faces stacked in each, and keeps the level count in the cache key.
- **Level of detail.** log2 of the pixel's footprint in texels (the longer of how far the coordinates move a pixel
  right and a pixel up, times the texture's size) plus the bias (`TextureLod`). Above 0 the texture is minified and
  the min filter (`PARAM` bit 2) applies, else the mag filter (bit 1). The level is that value clamped to the min
  and max levels (`TextureLevel`); the mip filter (bit 24) takes the nearest level or blends the two around it in
  1/256ths. The software works the footprint out exactly per pixel (the barycentric weights move by constant steps,
  the perspective divide by its derivative); the GPU renderer uploads every level and takes `ddx`/`ddy` in its
  shader, scaled to console pixels (`texl` in the state: log2 of the internal resolution).
- **HD packs.** A replacement keeps its own levels made on the GPU and its footprint rule (Texture packs above); the
  software samples a replacement's single level with the mag filter, as before.
- shortcut: cube maps and projected textures on unit 0 are read at level 0 with the mag filter, shadow textures at
  level 0 filtered (none of SMT IV's draws uses a cube map; 972 field draws project).

The summary line of `personarm_ctr run` counts the draws that have a texture with mip levels or a min filter of its
own (`N with mipmaps or a min filter`). Measured (the map tour, both renderers, before → after):

- **Draws.** 43,434 of the field draws in the 159 areas read mip levels or their min filter (0 before: every one
  sampled its first level with the mag filter). battle1: 18,390. The title menu: 280, drawn at their size, so its
  frames are pixel-identical to before on both renderers; battle1's battle frames differ in 33 pixels (at most 9).
- **Renderers agree better.** Software 1x against GPU 3x, mean difference of the top screens at full size: 2.08 →
  1.93; better in 100 areas, worse in 1 (`m010_05`, flickering particles). The most in the city streets, far
  away: `m005_06` 5.21 → 4.02, `m006_02` 4.79 → 3.76. (The tour's own measure, on 4x smaller frames, is unchanged:
  mean 1.29 → 1.30, largest 3.5 both.)
- **Speed** (GPU 3x, on a busy PC, so noisy): a field area (Load Game, frames 1,500-3,000 drawn) 11.9 →
  12.4 ms per frame on average over 9 runs each, alternating, the last 7 pairs from -17% to +10%; battle1 90.7 /
  104.4 → 101.9 / 106.5 fps, median frame 1.10 / 0.77 → 1.09 / 0.74 ms.

## Not there yet

- Procedural textures, gas, stencil, logic ops other than copy, geometry shaders (a draw that needs one is skipped and counted under "not implemented"), LITP.
- Depth values are not bit exact (24-bit float vertex math is done in host floats), nor are combiner rounding and
  dot3: close enough for the screens, to compare with the console when a scene shows a difference.
- Vertex arrays and indexed draws are written and unit tested only in the simplest form: the first 3D scene will
  check them.

Fragment lighting (`gpu/lighting.cpp`: up to eight lights, the 24 lookup tables, spotlights, distance
attenuation, Fresnel, the shadow and bump map terms), fog (the 128-entry table by depth) and projected textures on
unit 0 are drawn; they came with burning Tokyo, the first lit scene. The summary line of `personarm_ctr run` names
what a run asked for that is not drawn yet (`not drawn yet: ...`), so a new scene says what it needs.

## Sources and licences

Register numbers, formats and the shader instruction set from 3dbrew.org. Behaviour (GSP commands and interrupts,
display transfer flags, buffer orientation, clipping planes, the combiner buffer) checked against Zakuro's GPU
(crates/zakuro-gpu and its gsp service, MIT, THIRD_PARTY_NOTICES.md), the only emulator the rasterizer adapts
from; lighting and fog follow its lighting and fog modules. Shadow passes, shadow textures and cube faces follow
Azahar's software renderer (GPLv3 or later). Texture packs follow Azahar's custom texture manager
(GPLv3 or later) and use Google's CityHash64 (MIT).

## Reproducing

```sh
personarm_ctr run "<SMT IV USA>.3ds" --native <prepared library> --frames 600 --mute --dump-frame 600 frame600.png
# the speed table: the same frames every run, the time line in the summary
personarm_ctr run "<SMT IV USA>.3ds" --native <prepared library> --frames 2400 --mute --fixed-clock \
    --input-script <"650 A", "900 A", "1200 A", "1500 A", one per line> --save-dir <empty folder> \
    --dump-frame 1100 a.png --dump-frame 1400 b.png
personarm_ctr run "<SMT IV USA>.3ds" --native <prepared library> --window --mute
```
