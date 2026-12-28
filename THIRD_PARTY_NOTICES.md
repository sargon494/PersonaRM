# Third-party notices

PersonaRM itself is GPL-3.0-or-later (see [LICENSE](LICENSE)). It ships or embeds these works by others:

- **Input Prompts** by Kenney ([www.kenney.nl](https://www.kenney.nl)), CC0 1.0 (public domain): the PlayStation,
  Xbox and Nintendo Switch button glyphs that replace the games' button icons (docs/CONTROLLER_GLYPHS.md),
  embedded in `personarm_sdl`. Files and license: [third_party/kenney-input-prompts/](third_party/kenney-input-prompts/).
  Not required by the license, given gladly: thank you, Kenney!
- **Barlow** and **Barlow Condensed** (SIL Open Font License 1.1): the launcher's fonts, embedded in the launcher. The
  licence is [at the end of this file](#barlow-fonts-license).
- **SDL3** (zlib license): window, input and audio of `personarm_sdl`; the launcher reads controllers with it.
- **TinyCC** (LGPL-2.1): the compiler `personarm_native` and `personarm_ctr` use on your PC; its license and source
  location are in `licenses/` of the release archive.
- **Azahar** (github.com/azahar-emu/azahar, GPLv3 or any later version): `personarm_ctr`'s stand-in for the console's bad word
  list (`src/ctr/runtime/fs.cpp`) has the layout and placeholder contents of its open bad word archive.

## 3DS (Shin Megami Tensei IV, docs/CTR_RUNTIME.md)

Shipped as programs built by our release workflow at the commits pinned in `games/smt4/Cargo.toml`: `3dsrecomp(.exe)`,
which `personarm_ctr prepare` runs on your PC to turn your own copy of the game's code into C, and `smt4(.exe)`, the
3DS runtime of the Classic engine, which compiles your copy of the game's code itself as it starts. Each is under the MIT License below. The Rust crates inside both
programs and the launcher (MIT, Apache-2.0 and similar) have their names, licences and notices in `licenses/Rust-crates.txt` of the
release archive.

- **3dsrecomp** (github.com/fearkov/3dsrecomp), Copyright (c) 2026 fearkov: the recompiler (`3dsrecomp(.exe)`), and
  its runtime crate inside `smt4(.exe)`. MIT as declared in its Cargo.toml (the repository has no LICENSE file).
  `src/ctr/recomp.h`, the interface header `personarm_ctr` compiles the game's code with, is adapted from its
  `abi/recomp.h`.
- **Zakuro** (github.com/fearkov/zakuro), Copyright (c) 2026 fearkov: the desktop program `smt4(.exe)` is
  built from, and the base of the engine inside it (next entry).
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
- **Mido** (github.com/K1ngst0m/Mido), Copyright (c) 2026 SMT4A Recomp contributors: the engine inside `smt4(.exe)`,
  a fork of Zakuro (Copyright (c) 2026 fearkov) with its own ahead-of-time ARM compiler (`zakuro-aot`) and its copy
  of 3dsrecomp's runtime crate (`recomp-abi`). Used as a pinned dependency (`games/smt4/engine/Cargo.toml`); its
  source is not in this repository.
- **UprisingNX**, Copyright (c) 2026 Angle-Brackets & UprisingNX contributors: parts of the floating-point code in
  Mido's `zakuro-cpu`, inside `smt4(.exe)`.
- **smt4-recomp** (github.com/Invictus-potens/smt4-recomp), Copyright (c) 2026 felip: `games/smt4` (the program's
  crate and its `Cargo.lock`), the enhancements in `games/smt4/overrides` and `games/smt4/engine/src/smt4.rs` (widescreen, EXP and Macca multipliers,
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

## Barlow fonts license

```
Copyright 2017 The Barlow Project Authors (https://github.com/jpt/barlow)

This Font Software is licensed under the SIL Open Font License, Version 1.1.
This license is copied below, and is also available with a FAQ at:
http://scripts.sil.org/OFL


-----------------------------------------------------------
SIL OPEN FONT LICENSE Version 1.1 - 26 February 2007
-----------------------------------------------------------

PREAMBLE
The goals of the Open Font License (OFL) are to stimulate worldwide
development of collaborative font projects, to support the font creation
efforts of academic and linguistic communities, and to provide a free and
open framework in which fonts may be shared and improved in partnership
with others.

The OFL allows the licensed fonts to be used, studied, modified and
redistributed freely as long as they are not sold by themselves. The
fonts, including any derivative works, can be bundled, embedded, 
redistributed and/or sold with any software provided that any reserved
names are not used by derivative works. The fonts and derivatives,
however, cannot be released under any other type of license. The
requirement for fonts to remain under this license does not apply
to any document created using the fonts or their derivatives.

DEFINITIONS
"Font Software" refers to the set of files released by the Copyright
Holder(s) under this license and clearly marked as such. This may
include source files, build scripts and documentation.

"Reserved Font Name" refers to any names specified as such after the
copyright statement(s).

"Original Version" refers to the collection of Font Software components as
distributed by the Copyright Holder(s).

"Modified Version" refers to any derivative made by adding to, deleting,
or substituting -- in part or in whole -- any of the components of the
Original Version, by changing formats or by porting the Font Software to a
new environment.

"Author" refers to any designer, engineer, programmer, technical
writer or other person who contributed to the Font Software.

PERMISSION & CONDITIONS
Permission is hereby granted, free of charge, to any person obtaining
a copy of the Font Software, to use, study, copy, merge, embed, modify,
redistribute, and sell modified and unmodified copies of the Font
Software, subject to the following conditions:

1) Neither the Font Software nor any of its individual components,
in Original or Modified Versions, may be sold by itself.

2) Original or Modified Versions of the Font Software may be bundled,
redistributed and/or sold with any software, provided that each copy
contains the above copyright notice and this license. These can be
included either as stand-alone text files, human-readable headers or
in the appropriate machine-readable metadata fields within text or
binary files as long as those fields can be easily viewed by the user.

3) No Modified Version of the Font Software may use the Reserved Font
Name(s) unless explicit written permission is granted by the corresponding
Copyright Holder. This restriction only applies to the primary font name as
presented to the users.

4) The name(s) of the Copyright Holder(s) or the Author(s) of the Font
Software shall not be used to promote, endorse or advertise any
Modified Version, except to acknowledge the contribution(s) of the
Copyright Holder(s) and the Author(s) or with their explicit written
permission.

5) The Font Software, modified or unmodified, in part or in whole,
must be distributed entirely under this license, and must not be
distributed under any other license. The requirement for fonts to
remain under this license does not apply to any document created
using the Font Software.

TERMINATION
This license becomes null and void if any of the above conditions are
not met.

DISCLAIMER
THE FONT SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO ANY WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT
OF COPYRIGHT, PATENT, TRADEMARK, OR OTHER RIGHT. IN NO EVENT SHALL THE
COPYRIGHT HOLDER BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
INCLUDING ANY GENERAL, SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL
DAMAGES, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF THE USE OR INABILITY TO USE THE FONT SOFTWARE OR FROM
OTHER DEALINGS IN THE FONT SOFTWARE.
```
