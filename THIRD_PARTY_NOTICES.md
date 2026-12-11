# Third-party notices

PersonaRM itself is GPL-3.0-or-later (see [LICENSE](LICENSE)). It ships or embeds these works by others:

- **Input Prompts** by Kenney ([www.kenney.nl](https://www.kenney.nl)), CC0 1.0 (public domain): the PlayStation,
  Xbox and Nintendo Switch button glyphs that replace the games' button icons (docs/CONTROLLER_GLYPHS.md),
  embedded in `personarm_sdl`. Files and license: [third_party/kenney-input-prompts/](third_party/kenney-input-prompts/).
  Not required by the license, given gladly: thank you, Kenney!
- **SDL3** (zlib license): window, input and audio of `personarm_sdl`.
- **TinyCC** (LGPL-2.1): the compiler `personarm_native` uses on your PC; its license and source location are in
  `licenses/` of the release archive.

## 3DS (Shin Megami Tensei IV, docs/CTR_ROADMAP.md)

Not shipped: `personarm_ctr prepare` fetches these at the commits pinned in `games/smt4/Cargo.toml` and builds them
on your PC, into the game program it makes from your own copy of the game. Each is under the MIT License below.

- **3dsrecomp** (github.com/fearkov/3dsrecomp), Copyright (c) 2026 fearkov: the recompiler, and its runtime crate
  linked into the program. MIT as declared in its Cargo.toml (the repository has no LICENSE file).
- **Zakuro** (github.com/fearkov/zakuro), Copyright (c) 2026 fearkov: the 3DS runtime the program is built on.
- **smt4-recomp** (github.com/Invictus-potens/smt4-recomp), Copyright (c) 2026 felip: `games/smt4` (the game crate,
  its `build.rs` and `Cargo.lock`), the order of the steps and the tool detection in `src/ctr/prepare.cpp`, the
  enhancements in `games/smt4/overrides` (widescreen, EXP and Macca multipliers, easy recruit), their code patches
  (`kCodePatches` in `src/ctr/prepare.cpp`) and their cheat codes (`smt4_cheats` in `launcher/src/model.rs`) are
  adapted from it.

```
MIT License

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
