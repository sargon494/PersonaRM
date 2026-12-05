# Controller glyphs

The games draw PS1 button icons in a few menus. With `input.glyphs` (CLI `--glyphs`, launcher Settings >
Controls "Button icons") `personarm_sdl` draws the button of the player's controller over each one:
PlayStation (modern style), Xbox or Nintendo Switch. Display only: VRAM, emulation and save states are
unchanged. No game data is in this document or in the repository: only where the icons are and how they are
recognised.

| `input.glyphs` | Glyphs |
|---|---|
| `auto` (default) | from the first connected gamepad (`SDL_GetGamepadType`): Xbox 360 / One / Series = Xbox, PS3 / PS4 / PS5 = PlayStation, Switch Pro / Joy-Con = Nintendo. No gamepad (keyboard), or another kind (generic pads, GameCube) = the original icons |
| `playstation`, `xbox`, `nintendo` | that layout, whatever is connected |
| `off` | the original icons |

**Which button.** An icon shows the host button that presses that PS1 button under `input.gamepad`
(docs/SETTINGS.md), so a remap moves the glyph too. By default SDL's face buttons are positional (south = PS1
×, east = ○, west = □, north = △): the Japanese discs confirm with ○, which is the east button, so their ○
icon is Xbox **B** and Nintendo **A**; the US disc confirms with ×, the south button (Xbox A, Nintendo B).
L1 / R1 = LB / RB on Xbox, L / R on Nintendo. A PS1 button mapped to a button without a glyph (a stick
click, a d-pad direction) or unbound keeps the game's icon.

Images: [Input Prompts](https://kenney.nl/assets/input-prompts) by Kenney (CC0), 128 px, in
`third_party/kenney-input-prompts/` and embedded in `personarm_sdl` at build time (`cmake/embed_glyphs.cmake`):
nothing to install or find at run time. See THIRD_PARTY_NOTICES.md.

## How the icons are found

All icons found so far live in one **system sheet**: a 4-bit texture page at VRAM (960, 256) (texpage `0x1F`
or `0x3F`, the same page with another blend mode) that the menus and the battle HUD sample with several CLUTs.
EP JP (SLPS-02785), EP US (SLUS-01158) and IS (SLPS-02100) hold the same icon texels there, so one table fits
the three discs.

| Icon | Sheet texels (U, V, W x H) | Drawn as | Seen in | Texel hash |
|---|---|---|---|---|
| □ | 200, 104, 16 x 16 | sprite (GP0 64h-67h) | (in the sheet; not seen drawn yet) | `778A76EE` |
| △ | 200, 120, 16 x 16 | sprite | item menu: the EVENT ITEMS switch (EP JP, EP US) | `CFCD4AEE` |
| × | 200, 136, 16 x 16 | sprite | (not seen drawn yet) | `DD5924CE` |
| ○ | 200, 152, 16 x 16 | sprite | (not seen drawn yet) | `DE9D6BC6` |
| L1 | 0, 224, 24 x 16 (label in the top-left 18 x 10) | 4-point quad, 1:1 | battle, Analyze: previous page, under the left arrow (EP JP, EP US) | `97895517` |
| R1 | 0, 240, 24 x 8 (label in the left 19 x 8) | 4-point quad, 1:1 | battle, Analyze: next page, under the right arrow (EP JP, EP US) | `5EDFA144` |

Recognition (`src/rendering/controller_glyphs.*`, `GlyphSpotter`), on the 1x GPU that every renderer runs:

1. Every textured rectangle, and every textured quad drawn as tall as its texels, of an icon's texel size
   (16 x 16, 24 x 16, 24 x 8) is hashed: FNV-1a over its texels as CLUT indices, so any palette (the
   greyed-out and highlighted variants) matches, wherever the sheet is uploaded. The 12 x 12 font and 3D are
   never hashed.
2. A known hash records a **hit**: the VRAM rect the sprite was drawn to (drawing offset and widescreen
   squeeze applied; for L1 / R1 the label's part of it) and a checksum of the pixels it left there.
3. Each presented picture takes the hits inside the display area whose pixels are still the same: an icon
   that was cleared, covered, faded or scrolled away loses its glyph with it, and a double-buffered menu
   keeps one hit per buffer.
4. The host maps the rect to the window (resolution scale, integer scaling, the 16:9 / 21:9 box) and draws
   the glyph image so that its opaque part covers the icon, centred on it. The glyphs are drawn into the
   picture before `--screenshot` reads it.

Not icons: the Config screen's map rotation "L1 R1 / L2 R2" is text in the 12 x 12 font (letters and digits),
so it keeps the PS1 names. The sheet also holds a d-pad, START / SELECT words and a small "× GO ○ PASS" strip
(U 64..128, V 240..248) whose screens were not found; dialogue text in the font has no button glyphs in the
scenes checked.

## Finding more icons

`PRM_GLYPH_DUMP=<dir> personarm_sdl ...` writes every distinct small sprite (6..48 texels) once as
`<hash>_<W>x<H>_tp<texpage>_uv<U>_<V>.png` (decoded with the CLUT of its first draw) and logs each draw
(`[glyphs] sprite <hash> ... at <x>,<y>`). Find the icon's PNG, add its hash to `kIcons` with the button and,
if the icon is part of a larger sprite, the icon's rect inside it.

## Verified

`personarm_sdl` from save states, 3x window, software and GPU renderer, `--glyphs off|playstation|xbox|nintendo`:

| Disc | Screen | Icons |
|---|---|---|
| EP US | main menu > Item | △ |
| EP JP | main menu > Item | △ |
| EP US | battle > Analyze (event battle 1) | L1, R1; also at 16:9 with the GPU renderer at 4x |
| EP JP | battle > Analyze (event battle 1) | L1, R1 |
| EP US | main menu > Item, `--interp 120`, GPU renderer 2x | △ |
| IS (fan-translated image) | battle > Analyze (event battle, Prince Taurus) | none drawn: IS's Analyze uses tabs without L1 / R1 icons; the output is identical with every setting |

Not verified: an icon drawn in IS (its sheet holds the same icon texels, but no screen checked draws one; the
item menu was not reachable from the save states used), a real gamepad of each kind for `auto` (the type
strings come from SDL), Linux.
