# Third-party notices

PersonaRM itself is GPL-3.0-or-later (see [LICENSE](LICENSE)). It ships or embeds these works by others:

- **Input Prompts** by Kenney ([www.kenney.nl](https://www.kenney.nl)), CC0 1.0 (public domain): the PlayStation,
  Xbox and Nintendo Switch button glyphs that replace the games' button icons (docs/CONTROLLER_GLYPHS.md),
  embedded in `personarm_sdl`. Files and license: [third_party/kenney-input-prompts/](third_party/kenney-input-prompts/).
  Not required by the license, given gladly: thank you, Kenney!
- **SDL3** (zlib license): window, input and audio of `personarm_sdl`.
- **TinyCC** (LGPL-2.1): the compiler `personarm_native` and `personarm_ctr` use on your PC; its license and source
  location are in `licenses/` of the release archive.
- **Azahar** (github.com/azahar-emu/azahar, GPLv3 or any later version): `personarm_ctr`'s stand-in for the console's bad word
  list (`src/ctr/runtime/fs.cpp`) has the layout and placeholder contents of its open bad word archive.

## 3DS (Shin Megami Tensei IV, docs/CTR_RUNTIME.md)

Shipped as programs built by our release workflow at the commits pinned in `games/smt4/Cargo.toml`: `3dsrecomp(.exe)`,
which `personarm_ctr prepare` runs on your PC to turn your own copy of the game's code into C, and `smt4(.exe)`, the
3DS runtime that runs the code compiled from it. Each is under the MIT License below. The Rust crates inside both
programs (MIT, Apache-2.0 and similar) have their names, licences and notices in `licenses/Rust-crates.txt` of the
release archive.

- **3dsrecomp** (github.com/fearkov/3dsrecomp), Copyright (c) 2026 fearkov: the recompiler (`3dsrecomp(.exe)`), and
  its runtime crate inside `smt4(.exe)`. MIT as declared in its Cargo.toml (the repository has no LICENSE file).
  `src/ctr/recomp.h`, the interface header `personarm_ctr` compiles the game's code with, is adapted from its
  `abi/recomp.h`.
- **Zakuro** (github.com/fearkov/zakuro), Copyright (c) 2026 fearkov: the 3DS runtime `smt4(.exe)` is built on.
  PersonaRM's own 3DS runtime in `src/ctr/runtime` (in `personarm_ctr`) adapts its kernel, scheduler, run loop
  and services (input and save data among them, keeping saves in its folder layout), and the RomFS builder for the
  system's bad word list; its ARM11 interpreter there follows the behaviour of Zakuro's CPU (zakuro-cpu) and of
  3dsrecomp's `recomp.h` helpers; `src/ctr/audio` and `src/ctr/runtime/dsp.cpp` adapt its audio DSP (voices,
  mixer, the dsp::DSP service), `src/ctr/runtime/y2r.cpp` its y2r:u service;
  its GPU (`src/ctr/gpu`, `src/ctr/runtime/gsp.cpp`) follows Zakuro's GSP service and software rasterizer (display
  transfer, buffer orientation, clipping, texture combiners), and `src/ctr/gpu/lighting.cpp` and the fog its
  fragment lighting and fog. The in-game menu both game hosts share (`src/ui/ingame_menu.h`) follows the layout of
  Zakuro's in-game menus (a Paused page, then Settings in sections, controls bound by choosing and pressing); ideas
  only, no code.
- **smt4-recomp** (github.com/Invictus-potens/smt4-recomp), Copyright (c) 2026 felip: `games/smt4` (the program's
  crate and its `Cargo.lock`), the enhancements in `games/smt4/overrides` (widescreen, EXP and Macca multipliers,
  easy recruit), their code patches (`kCodePatches` in `src/ctr/prepare.cpp`) and their cheat codes (`smt4_cheats`
  in `launcher/src/model.rs`) are adapted from it.
- **mido**, the framework of SMT4A Recomp, Copyright (c) 2026 SMT4A Recomp contributors: the free camera of
  `src/ctr/camera.cpp` (and the synthetic cases of its unit test) is adapted from its camera rig, itself adapted
  from devberry-m's Masakado camera (github.com/K1ngst0m/Masakado, pull request 14).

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

### 3DS shadows and cube maps (`src/ctr/gpu/texture.cpp`, `pica.cpp`, `pica_gpu.cpp`)

- **Azahar** (github.com/azahar-emu/azahar), Copyright 2023-2026 Citra Emulator Project / Azahar Emulator Project,
  GPLv3 or any later version (as PersonaRM): the shadow pass's depth and density writes, the shadow texture test and
  the cube map's face selection are adapted from its software renderer (`src/video_core/renderer_software`) and its
  fragment shader generator (`src/video_core/shader/generator/glsl_fs_shader_gen.cpp`).

### 3DS texture packs (`src/ctr/gpu/texture_pack.cpp`)

- **Azahar** (github.com/azahar-emu/azahar), Copyright 2023-2026 Citra Emulator Project / Azahar Emulator Project,
  GPLv3 or any later version (as PersonaRM): the pack layout, file names, `pack.json` options and both texture hashes
  follow its custom texture manager (`src/video_core/custom_textures`, `src/video_core/rasterizer_cache`), so packs
  made for it load unchanged.
- **CityHash** (github.com/google/cityhash), Copyright (c) 2011 Google, Inc., by Geoff Pike and Jyrki Alakuijala,
  MIT License (the text above, with Google's copyright line): `CityHash64`, the hash packs name textures by, adapted
  from the copy in Azahar's `src/common/cityhash.cpp`.
