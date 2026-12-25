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
two texture units, and mipmapped textures sampled at level 0. Their scrambled look (blocky noise, two half-height
copies side by side) came from one bug: `DecodeTexel` stepped 64 bytes per ETC1 8x8 tile (128 with alpha), twice
the real size (four 4x4 blocks of 8 bytes, 16 with alpha), so every texture wider than one tile read the wrong
tiles. `personarm_ctr run --dump-textures <dir>` writes each texture a draw reads as PNG
(`<address>_<w>x<h>_f<format>_<checksum>.png`, once per content), which is how it was found.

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

## Not there yet

- Fragment lighting, fog, procedural textures, shadow and cube textures, mipmaps, stencil, logic ops other than
  copy, geometry shaders (a draw that needs one is skipped and counted under "not implemented"), LITP.
- `Bind` reads the magnification filter for minification too.
- Depth values are not bit exact (24-bit float vertex math is done in host floats), nor are combiner rounding and
  dot3: close enough for the screens, to compare with the console when a scene shows a difference.
- Vertex arrays and indexed draws are written and unit tested only in the simplest form: the first 3D scene will
  check them.

## Later, designed for but not written

- **Internal resolution.** Everything is drawn at the console's resolution into guest memory, which the CPU can read
  back. A scaled renderer keeps a host-side copy of each color buffer at N times the size, keyed by its address and
  format (Zakuro's `scaled_screen` model): draws go to the copy, display transfers copy between copies, and memory
  is written back only when the game reads a buffer (a texture from a render target, a CPU read). The rasterizer's
  window coordinates are already floats with the viewport applied in one place (`Pica::Rasterize`), which is where
  the scale goes; an OpenGL or Vulkan backend would replace that function and the transfer engine behind the same
  `Pica` interface.
- **Texture packs** in the Citra/Azahar custom texture format (docs/CTR_ROADMAP.md, milestone 3): `Pica::Bind` is the
  one place a texture is read, so a pack lookup goes there: hash the texture's bytes as those emulators do, look up
  the PNG (`pack.json` options, mipmaps), decode it with `src/loader/png_codec` once and sample it at its own size.
  Never shipped or downloaded by us.

## Sources and licences

Register numbers, formats and the shader instruction set from 3dbrew.org. Behaviour (GSP commands and interrupts,
display transfer flags, buffer orientation, clipping planes, the combiner buffer) checked against Zakuro's GPU
(crates/zakuro-gpu and its gsp service, MIT, THIRD_PARTY_NOTICES.md), the only emulator it adapts from.

## Reproducing

```sh
personarm_ctr run "<SMT IV USA>.3ds" --native <prepared library> --frames 600 --mute --dump-frame 600 frame600.png
# the speed table: the same frames every run, the time line in the summary
personarm_ctr run "<SMT IV USA>.3ds" --native <prepared library> --frames 2400 --mute --fixed-clock \
    --input-script <"650 A", "900 A", "1200 A", "1500 A", one per line> --save-dir <empty folder> \
    --dump-frame 1100 a.png --dump-frame 1400 b.png
personarm_ctr run "<SMT IV USA>.3ds" --native <prepared library> --window --mute
```
