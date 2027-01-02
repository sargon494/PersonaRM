# Our own 3DS runtime (design)

Decided by the owner: PersonaRM keeps **3dsrecomp** (the game's ARM11 code to C) and replaces **Zakuro** (the Rust
runtime: kernel, services, GPU, audio) with a C++ runtime of its own in `src/ctr/`; and the first **PLAY** must not
cost a 13-minute wait. This page is the feasibility study behind that, measured on the owner's PC, and the plan.
Step 4 of docs/CTR_ROADMAP.md.

## In short

- The generated C talks to its runtime through one header, `recomp.h` (ABI version 4): a register context, two page
  tables, eight callbacks, four exit reasons and a few exported tables. Nothing in it is Rust or Zakuro; a C++ host can
  run it as it is.
- **TinyCC compiles all of SMT IV's generated C (194 MiB, 6.7 million lines, 12,129 functions) in 5.5 s in one
  process (314 MB peak), 2.2 s on all cores**, against 464-520 s for today's gcc -O2. It needs one tiny shim
  (`__builtin_bswap32`, `__builtin_clz`), nothing else.
- **`3dsrecomp build` with TinyCC as its compiler goes from the image to a working DLL in 9.6 s** (6.9 s writing the
  C, 2.2 s compiling, 0.5 s linking). Zakuro runs that DLL to the same frames as today's build.
- TinyCC's code is about 2.5x slower than gcc -O2's (title screen, 3600 frames in 6.5 s instead of 2.6 s), still
  9x faster than the console; 1.8x slower with a TinyCC-friendly `recomp.h`. The interpreter alone runs it 4x faster
  than the console.
- `3dsrecomp.exe` is 1.5 MB stripped, imports only Windows' own DLLs, and is MIT: our release can ship it. Players then
  need no git, Rust or gcc.
- **First PLAY target: about 10-15 s** (as Persona 2), every later PLAY instant. **Milestone 0 reached it: 14-15.5 s
  the first time, 0.1 s after, nothing to install** (below). No interpreter phase is needed to get
  there; the interpreter is still needed for the code 3dsrecomp could not see.
- To the title screen SMT IV opens **11 services, uses 20 svcs and 47 service commands**: the first milestone of our
  runtime is much smaller than the 30 services of the exheader suggest.
- **Milestone 1, first part (headless): our runtime runs SMT IV's first 600 frames with the same services, the same
  service commands and the same svc counts (within 3) as Zakuro**, with no GPU or audio yet (below).
- **Milestone 2, first part: our own ARM11 interpreter** runs the code 3dsrecomp did not find, so the plain library
  `prepare` makes (no hints) runs the same 600 frames: the same services and service commands as Zakuro, svc counts
  within 5, 0.6 s (below).

## What was measured

All on the owner's PC: Intel Core i5-12400F (6 cores, 12 threads), 32 GB RAM, Windows 11, NVMe. Image: SMT IV USA.
Generated C: the output of the last preparation (3dsrecomp `c3f21f9`, no overrides), read-only, under
`D:\PersonaRM-scratch\ctr\`; nothing of it is in the repository. Compilers: gcc 16.2.0 (WinLibs, UCRT) and TinyCC
`0.9.28rc` at our pinned commit `205f264` (`cmake/TinyCC.cmake`), built as `tcc.exe` from the same source. Compile
timings with `scripts/ctr-compile-bench.ps1` (below-normal priority, biggest file first); speed with Zakuro
(`d49a868`, built from its pinned source) loading each DLL with `--recompiled`.

### The generated code

| | |
|---|---|
| files | 170 `codeNNN.c` (0.5-2.1 MB each) + `entries.c` (6.2 MB of tables) + `functions.h` + `recomp.h` |
| size | 203,809,449 bytes (194 MiB), 6,690,462 lines |
| functions | 12,129 (`f_XXXXXXXX` ARM, `t_XXXXXXXX` Thumb); 114,697 entry points (every block start and return point) |
| modules (CRO) | none: SMT IV loads no CRO, all of its code is in the executable |
| left to the interpreter at build time | 203 `INTERPRET(...)` sites, nearly all data that code discovery decoded as instructions (ASCII strings, `0xFFFFFFFF`) |
| GCC extensions | `__builtin_expect` (`LIKELY`), `__builtin_bswap32` (612 uses), `__builtin_clz` (13), `__attribute__((always_inline, noinline, cold, visibility))`; no statement expressions, computed goto, `__int128`, `typeof` or inline assembly |

### Compile time and memory

| Compiler | How | Wall time | CPU time (sum of files) | Peak RAM | DLL |
|---|---|---|---|---|---|
| TinyCC | one process, every file into a DLL | **5.5 s** | 5.5 s | 314 MB | 149 MB |
| TinyCC | a process per file, 1 / 6 / 12 at a time, then link | 10.5 / 2.4 / 1.8 s + 0.4 s link | ~9 s | ~25 MB each, 150 MB at 12 | 149 MB |
| TinyCC | `3dsrecomp build`, its own scheduler (12 jobs) | 2.2 s compile + 0.5 s link | | | 149 MB |
| gcc -O0 | 11 jobs | 116 s | 1,245 s | 1.13 GB for the slowest file | 251 MB |
| gcc -O1 | 11 jobs | 217 s | 2,325 s | 0.87 GB | 80 MB |
| gcc -O2 | 11 jobs | 464 s (`prepare`: 520 s) | 4,964 s | 1.45 GB (1.2 GB with 3dsrecomp's `ggc` options) | 87 MB |

The slowest file with gcc is `code067.c` (2.0 MB): 22 s at -O0, 57 s at -O1, 97-124 s at -O2, so even with
unlimited cores gcc cannot go under two minutes at -O2 or 20 s at -O0. TinyCC's slowest file takes 0.25 s. Today's
preparation adds about 4 minutes of Rust (the game crate and Zakuro) after the C.

### TinyCC compatibility

TinyCC compiles every file as it is, no errors. What needs care:

- `__builtin_bswap32` and `__builtin_clz` are not TinyCC built-ins: the calls compile to calls of undefined
  functions and the link fails. `scripts/ctr-tcc-shim.h`, passed with `-include`, defines them (5 lines). The
  generated code already guards `clz(0)`.
- `always_inline` and `__builtin_expect` are accepted and ignored. TinyCC inlines nothing: every guest load and store
  is a call to `mem_read32_in`, which calls `memcpy` in the C library. A `recomp.h` of our own can do better: the
  generated files include `"recomp.h"` from their own folder, and the ABI is the struct layout and the exports, not the
  helpers. Turning the 2/4/8-byte `memcpy` into plain loads and stores (x86-64 and ARM64 allow unaligned ones) took
  the TinyCC run from 6.5 s to 4.7 s; making the page-table fast path a macro is the next step.
- 64-bit integer maths, `float`/`double` VFP maths and `sqrt`/`sqrtf`/`fabs` compile and run. TinyCC never fuses a
  multiply and an add, which is what `-ffp-contract=off` asks of gcc.
- The DLL exports the tables through `__declspec(dllexport)`, which TinyCC honours.
- `3dsrecomp` checks its compiler with `--version`, which `tcc.exe` refuses; a two-line wrapper answered it for the
  measurement. In PersonaRM we compile with libtcc ourselves, so this does not matter (below).

### Speed of the code

`--headless 3600 --mute` (the title screen, 60 s of game time), the same runtime and GPU, only the code differs. Every
run drew the same 111,097 draws, 5,145 transfers and 6,860 fills. "MIPS" is Zakuro's count of guest instructions per
second of run.

| Code | 3600 frames in | frames/s | MIPS | vs gcc -O2 |
|---|---|---|---|---|
| gcc -O2, linked into the program (today) | 2.59-2.76 s | ~1,350 | 5,850-6,220 | 1 |
| gcc -O2, DLL | 2.36 s | 1,525 | 6,840 | 0.9 |
| gcc -O1, DLL | 3.44 s | 1,047 | 4,690 | 1.3 |
| gcc -O0, DLL | 4.67 s | 771 | 3,450 | 1.8 |
| TinyCC + our `memcpy` change | 4.66 s | 773 | 3,460 | 1.8 |
| TinyCC, as generated | 6.46-6.69 s | ~550 | 2,410-2,500 | 2.5 |
| interpreter only (`--interpreter`) | 15.10 s | 238 | 1,070 | 5.8 |

The console runs 60 frames/s. The title screen is a light scene; battles and the 3D map were not measured. Even so,
TinyCC's code at 9x the console's speed leaves room, and the GPU, not the CPU, sets the frame time in a normal run.

### 3dsrecomp itself

| | |
|---|---|
| `3dsrecomp build <image> <dir>`, TinyCC as `CC` | **9.6 s** in all: 6.9 s reading the image and writing the C, 2.2 s compiling, 0.5 s linking; the folder is 519 MB (C, objects, DLL) |
| building 3dsrecomp from source | 7 s with a warm cargo cache (docs/CTR_ROADMAP.md); a clone and cold cargo build on a player's PC is minutes |
| `3dsrecomp.exe` | 11.9 MB with debug info, **1.5 MB stripped**; imports only `KERNEL32`, `ntdll`, the UCRT (`api-ms-win-crt-*`), `bcryptprimitives`, `USERENV`, `WS2_32`: no MinGW or Rust DLL |
| licence | MIT, declared in its Cargo.toml (docs/CTR_ROADMAP.md): shipping the binary needs its copyright and permission notice next to it, which `THIRD_PARTY_NOTICES.md` already carries |

So the release can carry `3dsrecomp(.exe)` built by our release workflow from the pinned commit (Windows job; Linux
job for Linux), the way it carries `libtcc`.

For milestone 0 only: Zakuro as a program (`cargo build -p zakuro`, 2 min 55 s) is 142 MB, 20 MB stripped, and also
needs only Windows' own DLLs.

### What SMT IV asks for, to the title screen

`RUST_LOG=zakuro_core=trace`, 600 frames, summed with `scripts/ctr-trace-summary.sh`:

- **Services opened (11):** `APT:U` (206 times: a handle per call), `fs:USER`, `gsp::Gpu`, `hid:USER`, `dsp::DSP`,
  `cfg:u`, `ptm:u`, `ndm:u`, `ac:u`, `am:app`, `nim:aoc`. The other 19 of the exheader's 30 are not opened.
- **svcs (20):** `GetSystemTick` 0x28 (7,587), `ArbitrateAddress` 0x22 (6,723), `SendSyncRequest` 0x32 (4,767),
  `WaitSynchronizationN` 0x25 (4,345), `ClearEvent` 0x19, `SignalEvent` 0x18, `ReleaseSemaphore` 0x16,
  `SleepThread` 0x0A, `CloseHandle` 0x23, `ReleaseMutex` 0x14, and once or a few times `ControlMemory` 0x01,
  `CreateThread` 0x08, `CreateEvent` 0x17, `MapMemoryBlock` 0x1F, `CreateSemaphore` 0x15, `CreateAddressArbiter`
  0x21, `DuplicateHandle` 0x27, `ConnectToPort` 0x2D, `GetResourceLimit` 0x38, `GetResourceLimitCurrentValues` 0x3A.
- **Service commands (47 distinct):** mostly `gsp::Gpu` 0x000C (3,672, TriggerCmdReqQueue: a GPU command), `FSFile` Read
  0x0802 (301), `gsp::Gpu` 0x0008 (217, FlushDataCache), `srv:` 0x0005 (GetServiceHandle), `APT:U` 0x004B (AppletUtility); `dsp::DSP` loads its component and sets up
  its pipes; `fs:USER` opens the RomFS and the save archive.

### The interpreter fallback today

Zakuro reports 0.07% of guest instructions interpreted over 3600 frames and 0.30% over the first 600 (start-up runs
more code that discovery missed). These are not the 203 build-time sites (data); they are addresses the generated code
has no entry for, reached through a function pointer or a return 3dsrecomp did not see: `lookup` answers null, and
the run loop interprets one instruction at a time until r15 lands on an entry again.

## The ABI (recomp.h, version 4)

Everything the generated code needs, and so everything our runtime provides. Source: `abi/recomp.h` and
`docs/interface.md` in 3dsrecomp.

**The library exports** (data, from `entries.c`):

| Symbol | Type | Use |
|---|---|---|
| `recomp_abi` | `uint32_t` | must be 4; refuse to run otherwise |
| `recomp_generation` | `uint32_t` | code generator version (3 here) |
| `recomp_entry_count`, `recomp_entries` | `uint32_t`, `Entry[]` | `{address \| thumb bit, Code}` sorted by address: `lookup` is a binary search (+ a cache) |
| `recomp_module_count`, `recomp_modules` | `uint32_t`, `Module[]` | CRO modules: name, `*base` the host sets when it loads one, size, entries as offsets (none in SMT IV) |
| `recomp_origins` | `Origins[]` | per function, FNV-1a 64 hashes of its code pieces and the `stale`/`starts` arrays the host sets, so code that changed (a mod, another version) leaves for the interpreter |

**The host provides**, all through the context (the library imports nothing by name but `memcpy` and maths):

- `Context`: `r[16]` (r15 = the next instruction), the flags `n z c v q` one byte each, `thumb`, `ge`; `exclusive` and
  `exclusive_address`, the `ldrex`/`strex` monitor, which the code keeps itself (the host clears it on a thread
  switch); `budget` (instructions left); `exit`; `svc`; `depth` (C stack depth, unwinds at 2048); `tls` (CP15's
  thread ID register = the thread's TLS address); `read_pages`/`write_pages` (2^20 pointers each, one per 4 KiB page,
  null = through the host); `vfp` (32 words, s0-s31, dN = s2N:s2N+1) and `fpscr`, pointers so the interpreter shares
  them; `host`; `user` (ours).
- `Host` callbacks: `read8/16/32`, `write8/16/32` (an access whose page pointer is null or that crosses a page; I/O
  and watched memory), `interpret(ctx, address, opcode)` (one instruction the recompiler left; on a branch set r15 and
  `exit = EXIT_UNWIND`), `lookup(ctx, address | thumb)` (the code for an address, or null).
- Exits: `EXIT_NONE` (returned), `EXIT_SVC` (number in `svc`, r15 after the svc), `EXIT_BUDGET` (r15 = the first
  block not run), `EXIT_UNWIND` (anything else; carry on from r15).
- Guest calls are C calls; every return point is an entry, so the host can always resume from r15 with a fresh C
  stack: after an svc, a budget stop, a thread switch or a depth unwind. Switching guest threads is switching the
  context.
- Coprocessors: only CP15's thread ID is in the code; anything else goes to `interpret`. VFP short vectors are done
  by `vfp_vector` in the header.

**How Zakuro loads it.** Two ways, the same tables: `3dsrecomp port` links the code statically into one program (what
we ship today: `librecomp.a` + the Rust crate `games/smt4`), and `3dsrecomp build` makes a DLL/`.so` that Zakuro opens
with `--recompiled <path>` or finds in `%APPDATA%\3dsrecomp\<title>.dll`. Zakuro can also swap a fresh DLL in while a
game runs, between two steps (`loader::swap_recompiled`).

**Zakuro's fallback.** `crates/zakuro-core/src/recompiled.rs` (315 lines) is the host: `read*`/`write*` go to the
memory its interpreter uses, `interpret` copies the context into the interpreter (`zakuro-cpu`, 5,145 lines: ARMv6K
ARM and Thumb, VFPv2, CP15), runs one instruction and copies it back, and `lookup` is a binary search with a
65,536-slot cache. The run loop: look r15 up; code = call it with the budget; none = interpret one instruction; an
svc exit = the kernel. A whole game can run interpreted (`--interpreter`).

## First PLAY: the plan

| | Today | Target |
|---|---|---|
| tools on the player's PC | git, Rust's GNU toolchain, 64-bit gcc (the launcher offers to install them) | none |
| the recompiler | clone + cargo (7 s warm, minutes cold) | shipped prebuilt |
| write the C | part of the 8 min 23 s | 6.9 s |
| compile | gcc -O2, 8-9 min | libtcc in `personarm_ctr`: 2-6 s |
| make the program | cargo, ~4 min | none: the runtime loads the DLL |
| disk | 1.8 GB | ~150 MB (the C and objects deleted once the DLL is made) |
| **first PLAY** | **~13 min** | **~10-15 s** |
| later PLAYs | 0.1 s | 0.1 s: cache keyed on the image's `.code` hash, the 3dsrecomp commit, our `recomp.h` and the overrides, as `native_cache` does for Persona 2 |

How:

1. **Ship 3dsrecomp prebuilt** next to `personarm_ctr`, built by the release workflow at the pinned commit.
2. **Write the C only.** `3dsrecomp port`/`build` always compile too. Ask the author for a flag that stops after
   writing the C (small and generic); until then, prepare passes `CC` = a stub that answers `--version` and writes
   empty objects, or lets 3dsrecomp call `tcc.exe` (measured above: 9.6 s for everything).
3. **Compile with libtcc** in `personarm_ctr`, as `tools/personarm_native` does for Persona 2 (`tcc_compile_string`,
   `TCC_OUTPUT_DLL`, `-nostdlib`, its own `__chkstk`): our own `recomp.h` (same layout, `RECOMP_ABI 4`, no libc
   headers, the shim, plain loads and stores), the files split over a few `TCCState`s on threads into objects, linked
   into `smt4.dll`. The enhancements' overrides and code patches (`kCodePatches`) are C like the rest and go through
   the same compiler.
4. **The runtime loads the DLL** (`LoadLibrary`/`dlopen`, like `src/recomp/runtime/module_loader`), checks
   `recomp_abi`, hashes the pieces (`recomp_origins`) and runs.
5. **Later, only if a heavy scene needs it:** compile a gcc/clang -O1 DLL in the background at idle priority after
   the first PLAY (3.5 minutes at -O1) and use it from the next start. Not part of the first milestones: TinyCC's code
   runs the title screen 9x faster than the console.
6. **Interpreter while compiling:** not needed, the whole preparation is a progress bar of a few seconds. The
   interpreter is built anyway (milestone 2), for the 0.07-0.30% the code hands it, for stale functions, and to run a
   game with no DLL (`--interpreter`, like Persona 2's `--no-recomp`); at 4x the console's speed on the title screen
   it could even start the game during the compile, if a slower PC ever needs that.

## Milestone 0: done

What the release and the player's PC do, on Zakuro (since then Classic no longer needs prepare: "Classic on Mido",
below; prepare is as described here and serves Native):

- **The release ships** `3dsrecomp(.exe)` (built by `.github/workflows/release.yml` at the commit pinned in
  `games/smt4/Cargo.toml`) and `smt4(.exe)`, the runtime program built from `games/smt4` (Zakuro; the game's code
  is not linked in, `src/main.rs` is `zakuro::run(None)`), both stripped, Windows with a static C runtime. No Rust
  project ships: `check-release-files` allows exactly these two programs, `licenses/Rust-crates.txt` (the notices of
  every crate in them, `scripts/rust-licenses.py`) and the three override `.c` files of the enhancements, and still
  refuses any generated C, library of game code (`.dll`/`.so` other than SDL3 and libtcc), `.hints`, image or
  `code/`, `c/`, `native/` folder (`scripts/check-release-files.test.*`, a ctest).
- **`personarm_ctr prepare <image> --out <dir>`**, three steps: (1) checks the image; (2) runs the shipped
  recompiler, `3dsrecomp build <image> <dir>/c --overrides games/smt4/overrides`, with `CC` = `personarm_ctr` itself
  and `PRM_CTR_NO_CC=1`: 3dsrecomp has no write-the-C-only mode, so its compiler answers `--version` and compiles
  nothing (`NoCompiler`), and 3dsrecomp only writes the C; (3) compiles that C in-process with libtcc
  (`CompileGameCode`, one `TCCState`, `-nostdlib`, TinyCC serialises compiles within a process anyway) into
  `<dir>/smt4.dll` (`.so`), with our own `src/ctr/recomp.h` written over the generated one (same layout and
  `RECOMP_ABI 4`, no libc headers: `stdint.h`, `string.h`, `math.h`, `time.h` are it too; plain loads and stores;
  the `__builtin_bswap32` / `__builtin_clz` shim; `sqrtf`/`sqrt` as `sqrtss`/`sqrtsd`), the nine `kCodePatches`
  applied in memory, and a little support code (`memcpy`/`memset`/`memmove`, `__chkstk` and the DLL entry on Win64;
  the overrides' `GetTickCount64` is imported from kernel32, `clock_gettime` resolves from the runtime's C library on
  Linux). The C (194 MiB) is deleted afterwards unless `--keep-c`. The key in `<dir>/smt4.key` is a SHA-256 of the
  title and its `.code` hash, the recompiler's commit, our `recomp.h`, TinyCC's commit, the code patches and the
  overrides: when it matches, steps 2 and 3 are skipped. Progress lines are the same format as before (`step n/3`).
- **The launcher** has no tools check or Install buttons any more. PLAY runs prepare into `<data>/ctr/<title>/native`,
  then the watcher starts `smt4 <image> --recompiled <native/smt4.dll> --data ...` with the same settings, cheats and
  report (since "Classic on Mido", Classic starts `smt4 <image> --data ...` at once). The first PLAY of this version deletes the old `<data>/ctr/<title>/build` (1.8 GB) and says so in
  `logs/prepare.log`.

Measured on the owner's PC (USA image) with a release folder from `scripts/package-release.ps1`, `APPDATA` and
`LOCALAPPDATA` moved to a scratch folder and a `PATH` of only `C:\Windows\System32`, `C:\Windows` and PowerShell (no
git, cargo, rustc or gcc), the exact command the launcher builds (`--low-priority`):

| | |
|---|---|
| first PLAY's preparation | **13.9 s and 15.5 s** (two runs): image check 0.1 s, writing the C 7.3-8.2 s, compiling and linking 6.5-7.1 s |
| second PLAY's preparation | **0.1 s** (both steps skipped) |
| `native/` afterwards | 151 MB (`smt4.dll` 151.0 MB + the key), against 1.8 GB for the old build folder |
| the game through the watcher, `--mute --headless 3600` | 3600 frames in 4.47-5.09 s (5.5-5.7 s with start-up), 3,170-3,610 MIPS, 0.07% interpreted, 111,097 draws, 5,145 transfers, 6,860 fills (the same as the gcc build) |
| widescreen 16:9 + EXP x3 | `settings.toml`: `layout = "top_only"`, `top_shape = "wide16x9"`, `resolution = 3`; the cheat file has Widescreen 16:9, Hero EXP x3, Demon EXP x3, "3 cheats, 3 of them on" in the log |
| release zip (Windows) | 17.8 MB, from 8.4 MB (`smt4.exe` 22.0 MB, `3dsrecomp.exe` 1.1 MB, `Rust-crates.txt` 2.5 MB, uncompressed) |

Linux, in WSL (Ubuntu, glibc 2.43): `personarm_ctr` and the unit tests build and pass (the compile test loads a
library TinyCC made); prepare on the same image, output on `/mnt/d`: 18.7 s the first time, 0.07 s the second; the
library loads (`dlopen`: ABI 4, 114,697 entries, a non-executable stack, `clock_gettime` its only import). The game
program was not run there: building the runtime needs libclang (its camera crate's bindings), which that WSL does not
have; the release workflow installs `libclang-dev`.

Not done in milestone 0: the reference svc/IPC traces of the migration plan (below) were not saved again; they come
with milestone 1, where they are compared.

## Classic on Mido

Classic (`games/smt4`, the shipped `smt4(.exe)`) is Zakuro's desktop program at 14e5786 (0.2.33), unmodified, with its
engine crates replaced through `[patch]` by those of Mido (github.com/K1ngst0m/Mido, MIT, 5ec347e), a fork of that
same commit. Nothing of either is copied into this repository. Mido's compiler (`zakuro-aot`) turns the game's code
into x86-64/ARM64 in memory at each start, so Classic needs no `personarm_ctr prepare`, no library on disk and no
wait; Native still runs its own prepare.

`games/smt4/engine` is a small crate named `zakuro-core` that stands between the two: it re-exports Mido's and
replaces `loader::load`, which compiles the title (with the code patches of the player's mods) when no library was
named. `--recompiled <library>` and `--interpreter` work as before. Its `src/smt4.rs` has the enhancements of
`games/smt4/overrides` as hooks at function entries, for USA only, read from the same control bytes
(`0x004EFF00`-`05`) the launcher's cheats write. Each hook checks the instructions it expects at its address first.
A change to an enhancement must be made in both places while both engines exist.

Measured on the owner's PC (RTX 4070 SUPER, USA image, 3x, no window, uncapped, the same scripted input and saves):

| | Before (library from prepare) | Now |
|---|---|---|
| first PLAY's preparation | about 14 s | none |
| compiling at each start | none | 0.6-0.9 s |
| start to frame 300, first run / later runs | 1.3 s / 0.85 s | 1.9 s / 1.15 s |
| peak memory, title screen | 480-510 MB | 335-446 MB |
| title, 1,800 frames | 3.0 s | 3.3 s |
| new game and opening, 30,000 frames | 274 s, 7,451 frames over 1/60 s | 72 s, 11 frames |
| first battle, 6,450 frames | 48 s, 910 frames | 17 s, 15 frames |
| second battle, 8,700 frames | 89 s, 2,306 frames | 26 s, 18 frames |
| Naraku, 2,700 frames | 16 s, 130 frames | 5.6 s, 4 frames |

- **Saves**: the same files. A battle won and saved in both gives the same bytes, with EXP and Macca at x1 and at x3,
  and each engine loads the other's.
- **Save states** (F5 / F8) made by an earlier Classic are refused: they carry the engine's version (0.2.30 before,
  0.2.33 now). Load them in the old version and save in the game before updating.
- **Pictures**: equal or nearly equal; in battles the demons' portraits stay inside their frames now.
- **Hints**: Classic no longer records `smt4.hints` for prepare; Native records its own.
- Japan and Apocalypse USA run too, without enhancements: Japan through the opening to its first dungeon, Apocalypse
  through its opening to the first dialogue (headless, scripted input).

When moving the pin: `rev` is in `games/smt4/Cargo.toml` and `games/smt4/engine/Cargo.toml` and must be the same, and
Zakuro's must be the commit Mido is based on. Save states then break if their layout changed without a new version.

## Milestone 1, first part: the headless runtime

What exists, in `src/ctr/runtime/` (in `personarm_ctr_lib`, about 2,000 lines; behaviour follows Zakuro, MIT, so the
traces compare line for line):

| File | What |
|---|---|
| `abi.h` | `recomp.h`'s Context, Host and Entry as C++ sees them (recomp.h itself is C for TinyCC), offsets checked at build time |
| `memory.*` | FCRAM (128 MiB; application, system and base regions, pages taken from the bottom or the top), VRAM, DSP RAM, AXI WRAM with the config and shared pages; the two page tables of the Context and a table of physical pages |
| `loader.cpp` | opens the prepared library (`LoadLibrary`/`dlopen`, refuses an ABI other than 4), maps .text/.rodata/.data/BSS from the exheader and the decompressed `.code`, the stack, the config and shared pages, and makes the main thread at the entry |
| `kernel.cpp` | objects and handles, threads (one Context each, switched on svcs by priority, with Zakuro's starvation relief and costs), waits with timeouts, the run loop (frames, audio frames, preemption) and the svcs below |
| `services.cpp` | `srv:` and the IPC command buffer, then the title-screen services below; the RomFS builder for the system's bad word list |
| `dsp.cpp` | `dsp::DSP` and the audio frames; the firmware itself is `src/ctr/audio` (docs/CTR_AUDIO.md) |
| `runtime.h` | the Runtime, its threads and objects, and the service state |

**svcs (30):** ControlMemory 0x01, CreateThread 0x08, ExitThread 0x09, SleepThread 0x0A, Get/SetThreadPriority
0x0B/0x0C, CreateMutex 0x13, ReleaseMutex 0x14, CreateSemaphore 0x15, ReleaseSemaphore 0x16, CreateEvent 0x17,
SignalEvent 0x18, ClearEvent 0x19, MapMemoryBlock 0x1F, CreateAddressArbiter 0x21, ArbitrateAddress 0x22, CloseHandle
0x23, WaitSynchronization1/N 0x24/0x25, DuplicateHandle 0x27, GetSystemTick 0x28, ConnectToPort 0x2D (`srv:` only),
SendSyncRequest 0x32, GetProcessId 0x35, GetThreadId 0x37, GetResourceLimit 0x38, its limit and current values
0x39/0x3A, Break 0x3C, OutputDebugString 0x3D. Timers are not there yet (SMT IV does not use them to the title).

**Services:** `srv:`; `APT:U` (lock, Initialize with the Wakeup parameter, Receive/GlanceParameter, AppletUtility...);
`fs:USER` (the RomFS read from the image through `cartridge`, the system's bad word list built in memory, the play
coins' extra data in memory, save data answered "not formatted") and its file sessions; `gsp::Gpu` (the command queue
in shared memory taken and answered with the interrupts a GPU would raise, the frame interrupts, nothing drawn);
`hid:USER` (shared memory and events, nothing pressed); `dsp::DSP` (the pipes and the semaphore; the voices played and mixed, docs/CTR_AUDIO.md); `cfg:u`,
`ptm:u`, `ndm:u`, `ac:u`, `nim:aoc`; `am:app` has no command yet. Anything else stops the run with a message naming
it: an svc, a service, a command, a GX command, an unmapped access, or an instruction the interpreter does not have.

**How to run it** (nothing on screen; `--mute` for no sound, `--dump-audio <wav>` to keep it):

```
personarm_ctr prepare <image> --out <dir>
personarm_ctr run <image> --native <dir>/smt4.dll --frames 600 --trace ours.log --mute
scripts/ctr-trace-summary.sh ours.log                    # the same summary as Zakuro's trace
scripts/ctr-trace-diff.sh zakuro-trace.log ours.log      # each thread's first call that differs
```

**How far it gets.** Before the interpreter (milestone 2, below), the library `prepare` makes stopped after 6 svcs:
the game's start-up calls a constructor through a function pointer (`blx r0` to 0x003F19B0) that 3dsrecomp's analysis
did not find, and Zakuro interprets (0.30% of the first 600 frames). 3dsrecomp takes such places as
"hints" (`%APPDATA%\3dsrecomp\<title id>.hints`, `$XDG_DATA_HOME/3dsrecomp` on Linux, an address a line); the 520
places Zakuro interpreted in the measurement runs give 63 new functions, and with that library (prepared with
`APPDATA` pointing at a folder holding them; nothing of it in the repository, `.hints` files never ship) **all 600
frames run in under a second**: the same 11 services opened the same number of times (APT:U 206), the same 47 service commands
with the same counts, the same svcs, each count within 3 of Zakuro's (ArbitrateAddress 6,726 against 6,723,
SleepThread 1,200 against 1,198...). Per thread, the order matches Zakuro's for the first 1,360 calls of the main
thread and 1,848 of thread3; the first difference is timing, not a wrong answer: the sound thread (thread6) at its
345th call goes to its next audio frame one wait earlier, because our audio frames fall elsewhere than Zakuro's: a
block's overshoot at the boundaries, which Zakuro interprets up to (docs/CTR_AUDIO.md, "The sound thread's divergence"). The other threads' first differences are of the same
kind, a lock wait more or less in a loop that then goes on the same.

Shortcuts, each marked `shortcut:` in the code: `recomp_origins` is not checked, so changed code still runs
recompiled; the play coins and save data are not kept between runs (milestone 5); no input; thread slots are not
reused.

## Milestone 2, first part: the interpreter

`src/ctr/runtime/interpreter.*` (about 1,200 lines) runs one ARM11 instruction at a time on the same Context and page
tables as the recompiled code: ARMv6K ARM and Thumb (Thumb-1 with the ARMv6 additions), conditions, data processing,
all multiplies (long, DSP halfword, dual, most-significant), the ARMv6 media instructions (parallel add/sub plain,
saturating and halving, pack, saturate, extend, reverse, select, usad8), every load and store (halfword, doubleword,
ldm/stm, ldrex/strex in all sizes on the Context's monitor, swp), svc (leaves as the recompiled code's do), mrs/msr
(flags and GE), cps/setend as no-ops, VFPv2 single and double (arithmetic, short vectors, compares, conversions with
fpscr's rounding mode, vmrs/vmsr, vldr/vstr/vldm/vstm, the moves), and cp15's TLS register and cache operations.
Where the manual leaves a choice it does what the generated code does (rounding once, flush-to-zero on results, the
media helpers of `recomp.h`), so an instruction gives the same answer in both. An undefined instruction, a bkpt, an
unknown cp15 register or a branch to an unmapped page stops the run with a message naming the address and opcode.
No decode cache and no JIT.

The run loop (`RunCode` in `kernel.cpp`) calls the library's code where it has an entry and the interpreter
elsewhere, one instruction for one unit of budget, looking r15 up again after each, so the recompiled code takes over
as soon as execution reaches an address it knows. As in Zakuro, the interpreter also runs the last instructions
before a deadline when the budget left is shorter than the next block (this replaces the block overshoot of
milestone 1). `Host::interpret` (the instructions the generator left, `INTERPRET`) runs the same interpreter. Tests:
`tests/unit/test_ctr_interpreter.cpp`, per class of instruction (ARM, Thumb, VFP) and the hand-back to recompiled code.

**Measured** on the owner's PC, USA image, the library `prepare` makes with no hints:

| | stock library | library with Zakuro's 520 hints |
|---|---|---|
| 600 frames (`run --frames 600 --mute`) | **0.58-0.59 s** (whole process) | 0.6 s |
| instructions interpreted | 614,669 | 39,527 |
| svcs / requests | 31,061 / 4,767 | 31,055 / 4,767 |
| against Zakuro's trace | the same 11 services, the same 47 commands with the same counts; svc counts within 5 (ArbitrateAddress 6,728 against 6,723, SleepThread 1,200 against 1,198) | the same, within 3 |
| 3600 frames | 2.9 s, 728,420 interpreted | |

Per thread the stock run follows Zakuro's order for the first 1,410 calls of the main thread and 1,887 of thread3, and
all calls of the other five (thread4's 10,529 and thread6's 12,491 included); the first differences are timing, a
wait more or less, as in milestone 1. Hints are no longer needed to run; they still make the code faster (below, "Native coverage").

Not done yet in milestone 2: checking `recomp_origins` (stale functions to the interpreter), `--interpreter` (a run
with no library), and the instruction-by-instruction check against the generated code.

## All four parts together: the title menu

With the interpreter, input and saves, audio and the GPU in one build, the library `prepare` makes (no hints) and an
input script pressing A at frames 650, 900, 1200 and 1500 (`run --frames 2400 --mute --input-script ... --dump-frame ...`):

- the game formats its save data, plays its opening, shows the title menu (New Game, Load Game, Audio Settings,
  Add-On Content) and opens the Load screen, which says No Data;
- 2,400 frames took 107-116 s on the owner's PC (about 21 frames a second), almost all of it in the software
  rasterizer (786 million pixels); after the speed work in docs/CTR_GPU.md ("Speed") they take 21-22 s, about
  110 frames a second; 785,898 instructions interpreted;
- runs were not frame-for-frame repeatable: the console's clock starts at the host's local time and the game reads
  it, so the same scene came a few frames apart between runs. `--fixed-clock` starts it at 2026-01-01 instead, and
  two runs then dump the same frames byte for byte;
- both screens draw correctly, the opening's notice and the title logo included (the scrambled ETC1 textures were a
  tile size bug, docs/CTR_GPU.md).

## Native coverage and the code's speed

**Hints, found at run time.** `personarm_ctr run` notes each place the recompiled code went where the library has no
entry (a function pointer, a jump table, a return, or a call the interpreter ran) and adds it to `smt4.hints` next to
the library, the file and format Zakuro also writes. `prepare` reads that file, gives it to the recompiler as its hints
(through a data folder of its own, `<out>/recompiler`, never the player's `%APPDATA%\3dsrecomp`) and puts it in the
cache key, so the next PLAY rebuilds once with those places as functions, and skips again after that. The file lives
in the player's data folder (`<data>/ctr/<title>/native`) and never ships (`check-release-files` refuses `.hints`).
Budget stops are not noted: they end mid-block, which is not an entry.

**recomp.h macros.** TinyCC inlines no function, so every guest load and store was a call. The page-table fast paths
(`mem_read*`, `mem_write*`, the spans of `ldm`/`stm`, `load32`/`store32`) and the VFP register conversions are macros
now (GNU statement expressions, which TinyCC has): a call only when the page goes through the host. The library grows
from 144 to 208 MB; preparing takes as long as before.

Measured (title menu run of the section above, `--fixed-clock`, 2,400 frames, the owner's PC while other work ran;
"game code" as thread cycles inside `RunCode`, the same load for each pair):

| | before | after |
|---|---|---|
| instructions interpreted | 785,898 | **155,913** (after one run and one rebuild) |
| game code, thread cycles | 14.25-14.30 G (6.6 s) | 12.83-13.08 G (6.0 s) |
| the same on a quieter pair | 10.39 G (4.3 s) | 9.43 G (3.9 s) |
| frames 1100 and 1400 | | byte-identical |

Where the interpreted instructions were: 600,000 in one Thumb function at `0x00100FC8` (a Shift-JIS character
conversion the game calls only through a pointer, about 18,200 times), most of the rest in 60 other places reached the
same way; SMT IV loads no CRO. The 61 hints all start new functions. What is left (78,000 + 77,500) is the budget's
tail, which the interpreter runs as Zakuro does, and the rest of a block after a budget stop. A sampling profile of
`RunCode` puts 98% of the game code's time in the generated code itself and about 2% in the host (lookup, run loop,
interpreter): TinyCC keeps every value on the stack, so what is left to gain is in the generated code, not the runtime.

## Settings and enhancements on Native

`personarm_ctr run --data <data>` reads the files the launcher writes for Classic, so both engines get the same
options with no new wiring (`src/ctr/settings.{h,cpp}`, tested by `unit_test_ctr_settings`):

- **`<data>/../zakuro/settings.toml`** (top-level keys): `layout` (`stacked`, `side_by_side`, `large_top`,
  `single`, `top_only`, `bottom_only`), `top_shape` (`console`, `wide16x9`, `wide21x9`: the top screen shown that wide),
  `scale` (when `--scale` is not given), `volume` (0-1, the speakers' gain) and `mute`. The window and `--dump-frame`
  use the layout (a dump is the window's picture at the console's size, 427x240 for top only at 16:9). In the window,
  F11 or Alt+Enter toggles fullscreen, F9 moves to the next layout and F10 swaps top only / bottom only, until the run
  ends. `resolution` (1-8, default 3) is the internal resolution the GPU renderer draws at (`--resolution`), and
  `native_renderer` (`gpu`, the default, or `software`) picks the renderer (`--renderer`; Classic's own `renderer`
  key is left to it), docs/CTR_GPU.md.
- **settings.toml's `[native]` table** (the window only; Classic does not read it): `fast_forward_max` (2-16,
  default 4), `fast_forward_key` (default `Tab`) and `fast_forward_pad` (default `RightTrigger2`, R2 / RT): while
  either is held the window paces up to that many frames per console frame, shows one picture in that many and drops
  the sound (never played pitched up). Only the host's pacing changes: the emulated frames, and with `--fixed-clock`
  the clock, are the same. `touch_pad` (default `RightThumb`, R3): the right stick moves a cursor over the bottom
  screen (a cross, hidden two seconds after its last use) and that button touches there; a finger on a controller's
  touchpad (DualShock 4, DualSense) touches its spot; the mouse's left button still touches as before and wins over
  both. A controller in use that is unplugged pauses the game with a notice (`ui::ControllerLost`, the same in every game), until a controller is
  plugged in or a key or button is pressed. The launcher's 3DS Controls section sets these keys. The free camera's
  (`free_camera`, `camera_stick`, `camera_mouse`, `camera_invert_y`, `cursor_pad`) are below.
- **`layout = "single"`** (the window only; a headless run shows the top screen): the picture takes the window's shape,
  the top screen as large as it fits at its own shape (`top_shape`), and the bottom screen over it in a corner of the
  window. `overlay_key` (default `KeyT`) or `overlay_pad` (default `LeftThumb`, L3) hides it and brings it back. Hidden, it
  still shows while the controller's touch cursor is in use (`cursor_pad` held, the cursor moved or tapped in the
  last two seconds, a finger on the touchpad). `overlay_size` (`small`, `medium`, `large`: a third, a half, two thirds
  of the top screen's height) and `overlay_corner` (`bottom_right`, `bottom_left`, `top_right`, `top_left`) place it.
  A mouse press belongs to the screen it began on: dragged onto the overlay it does not touch, and the right button
  pressed on the overlay does not turn the camera. All four keys are in `[native]`; Classic has no such layout, so the
  launcher writes `large_top` for it.
- **`<data>/cheats/<TITLEID>.txt`** (Citra's format): the cheats that are on run once a frame before the frame, as
  Classic runs them. The launcher's enhancements are such cheats: each writes its control byte (`0x004EFF00`-`05`),
  which the overrides prepare compiled in (`games/smt4/overrides`) read, so Widescreen 16:9 / 21:9, Hero and Demon
  EXP, Macca and Easy Recruit work as on Classic (which has them in `games/smt4/engine`). Only plain writes (code types 0, 1 and 2) run; a cheat with other
  lines is skipped with a message.

### Free camera

SMT IV USA 1.0 only: the right stick, or the mouse while its right button is held, turns and tilts the field camera
(`src/ctr/camera.{h,cpp}`, adapted from the rig of mido, THIRD_PARTY_NOTICES.md; `unit_test_ctr_camera`).

- **How.** The game orbits the player at a yaw angle, tests that position against the walls and eases the view to it.
  Four `kCodePatches` call `smt4_camera`, which calls the pointer `smt4_camera_hook` the library exports: at the start
  and end of the field's controls (0x002D1DA0, 0x002D27EC), the end of the smaller character controller's
  (0x00264638) and the camera's placing (0x00276CAC). The hook adds the turn to the yaw, where L and R add theirs, and
  the tilt as the height the game adds on slopes, inside the game's own limits. Orbit, walls, easing and the walking
  direction stay the game's. They are calls at instructions rather than around the functions, because a function can
  stop midway for its budget and go on later; the interpreter's loop calls the same hook at the same addresses.
- **When.** Only while the field's controls run and nothing locks them (the three flags the game itself checks), so
  not in battles, menus or scenes. Without camera input nothing is written to the game's memory, and with the option
  off never. The runtime sets the pointer only when the code's hash is that version's (`kCameraCodeHash`); on any
  other game or version the camera and its menu page do not exist.
- **Controls.** 165 degrees a second to turn and 85 to tilt at full deflection and 100%, dead zone 0.18; a mouse
  count is 0.12 degrees. B, which centres the view, also levels it. In the field the right stick is the camera's and
  `cursor_pad` (default `LeftTrigger2`) held gives it to the touch cursor; everywhere else, and with the camera off,
  it is the cursor's. The pointer is captured only while the right button is held, and is back when it is let go, a
  menu opens, the window loses focus or the field's controls stop.
- **Preparation.** The patches are part of the library, so the first PLAY after the update prepares it again by itself.
- Input scripts take `stick x y` and `mouse x y` (motion each frame), to test it headless.

Checked headless on a save in Naraku (USA): turning, tilting to both limits beside a wall, walking after a turn, a
battle and its return, the game's menu. The whole machine after 300 frames of walking, L and R is byte-identical
without camera input, with the option off and the stick held, and with a library without the hooks; so is it in a
battle and in the menu with the stick held or not. The same turn all interpreted (61 million instructions) draws the
same pictures as compiled. Not met yet in the game: the smaller character controller (unit test only).

Checked headless (USA, `--fixed-clock`, the title menu script of the section above, 2,400 frames): with the
Widescreen 16:9 cheat the opening's 3D notice is drawn with a wider view (628 more triangles over the run, frames from
1100 on differ) and `top_only` + `wide16x9` dumps 427x240 with the notice in its right proportions; `side_by_side`
dumps 720x240 and `large_top` at 21:9 720x240 with the small bottom screen at the lower right. EXP and recruit were not
seen in a battle (the script does not reach one): their bytes are written by the same path as the widescreen one, and
the unit test checks them in memory.

## Past the title menu: New Game and the opening dream

The same build with `--fixed-clock`, New Game (UP then A on the title menu, which starts on Load Game), A pressed
every 40 frames through the text, the name typed on the game's own touch keyboard and the circle pad held up in the
two walkable scenes. Frame numbers are from those runs and repeat exactly:

| frame | scene |
|---|---|
| ~1,400 | title menu; New Game at 1,700 |
| ~2,900 | the dream opens: the hero walks toward a light, voices ask who he is |
| ~6,150 | name entry on the game's keyboard (bottom screen, touch); "Is ... correct?" Yes/No |
| ~7,000-9,800 | the movie after the name (Y2R decodes it), subtitles |
| ~10,000 | burning Tokyo, the first scene under the player's control (circle pad walks, B turns the camera) |
| ~14,000 | Walter's conversation |
| ~15,600 | the desert: walking up to Jonathan, his conversation |
| ~18,000 | the shore with the girl |
| ~19,000-26,000 | the opening movie (logo, the kingdom) |
| ~29,000 | the capital with Issachar; "Who will you talk to?" from ~30,000 |

What stopped it on the way, and the fix:

- **The bad word list.** After the name is confirmed the game checks it against the console's bad word list
  (`ngword:`). Ours had the files in a subdirectory and no `version.dat`, so the game's filter object stayed
  uninitialised and the check read through a null pointer. The archive now has the open list's layout: files in the
  root, `version.dat` and `0.txt`..`16.txt` (`fs.cpp`, `BuildRomFs`).
- **`y2r:u`**, the YUV to RGB converter the movie decoder uses: every command, the conversion run at once with the
  end event signalled (`runtime/y2r.cpp`, adapted from Zakuro). Rotation is not done.
- **Lighting, fog and projected textures** in burning Tokyo (docs/CTR_GPU.md).

Speed: the walkable 3D scenes draw at about 15-25 frames a second headless on the owner's PC (docs/CTR_GPU.md, "Where
it stands"); a window skips pictures to keep the game's speed. The movie decoder (frames 7,000-9,800) ran 126 million
instructions in the interpreter, not for missing entries but because its blocks are hundreds of instructions long:
generated code stopped short of one for the budget, and the interpreter ran up to the next entry. Now a budget stop
goes on in its own function (generated functions take any of their blocks as r15 through their dispatch,
`Library::Containing`), and a block longer than the budget left ends the slice a little early instead of being
interpreted: 5.9 million instructions interpreted to frame 9,800. Its ARMv6 byte instructions (uqsub8, uhadd8, uadd8,
usub8, uqadd8, ssub8, sel), a dozen calls each in TinyCC's code, are a few word operations now (`recomp.h`): the
movie's game code about 40% faster, for Classic too, as both loaded that library then. `run --fast-until N`
skips drawing until frame N, so a late scene is reached in a few minutes.

Not reached yet: the castle (B on the talk menu opens the kingdom map; Mikado Castle is its last entry), the first
battle and the game's save menu. The input script is the next thing to grow.

## Save states and Reset

`src/ctr/state.{h,cpp}`, tested by `unit_test_ctr_state` (and the DSP's part in `unit_test_ctr_audio`). A state is
the whole emulated machine at the end of a frame:

- **Memory**: FCRAM, VRAM, DSP RAM and AXI WRAM (the config and shared pages), stored as their pages that are not all
  zeros; the pages handed out per region; both page tables, as (virtual page, physical page, writable).
- **Kernel**: every thread (its CPU context, VFP registers, priority, TLS, what it waits on and until when), every
  object (events, mutexes, semaphores, address arbiters and their waiters, shared memory blocks, sessions and ports,
  the thread and process objects), the handle table, the scheduler's clocks (cycles, the next frame, audio frame and
  preemption), free TLS slots, pulsed events and the heap's top. There are no timers in the kernel yet.
- **Services**: fs:USER's open files (path, where in the image or the host file) and directories with their cursor,
  archives (a writable archive's folder and a file's host path are kept relative to the run's save folder, so a state
  follows it), the card's and SD card's busy times; APT, srv:; gsp::Gpu's shared block, interrupt event, the screens'
  registers and a queue held for a refresh; hid:USER's shared memory, events and ring positions; y2r:u's settings;
  dsp::DSP's pipes, semaphore, interrupts, and the DSP's 24 voices (queues, the buffer playing, its position, filters,
  ramps) and mixer.
- **GPU**: the register file, the vertex shader unit (program, swizzles, uniforms), the lighting and fog tables, a
  draw in progress (immediate vertices, the strip and list being assembled, a pending jump), and frame skipping's
  skipped buffers. The pictures themselves are in memory: before saving, what the host GPU renderer holds newer than
  memory is read back (`Pica::SyncMemory`); after loading, all its surfaces are marked stale and the decoded textures
  forgotten, so both rebuild from memory.

Not saved: the recompiled library (the code it runs is the game's), the host's pointers (set again on loading), the
counters of host time, and the save data itself (it lives in host files, which a state names but does not hold:
loading a state does not undo a save the game wrote since). The file is a 48-byte header (`PRMCTRST`, the format
version `kStateVersion`, a word over the sizes of the structs kept as their bytes, the title id, a 64-bit FNV-1a of the
game's decompressed code, the body's size and CRC-32) and the body; a state of another game, another version of it,
another format or a damaged one is refused with a message and the run untouched. A field added to a component goes
into its function in `state.cpp` and bumps `kStateVersion`. One function per component walks the fields both ways
(`StateIo` writing or reading), so saving and loading cannot disagree; a state loaded and saved again is the same
bytes, which the unit test checks for each component and for a whole runtime, also five frames after loading.

**Reset** loads a state taken in memory right after `Load`, before the first frame (the pause menu takes it when it
is made, a few MB as most memory is still zeros): a fresh kernel, the exe reloaded, frame 0; the console's clock is
the one it booted with.

**Where.** `personarm_ctr run --save-state N <file>` saves at the end of frame N (repeatable), `--load-state <file>`
starts the run from a state, at its frame (frame dumps and the input script go by the frame counter, which the state
carries). In the window, F5 saves to the current slot, F8 loads it, F6 / F7 pick slot 1-4, and the pause menu has
Reset and the slot row ("Saved N min ago" / "Empty"); files `<save dir>/states/slotN.state` (`--save-dir`, else
`<data>/user`), written whole or not at all (a `.tmp` renamed).

**Checked** headless (USA, `--fixed-clock --mute`, the owner's save and `scripts/b1.txt` of the first battle; both
renderers, the GPU one at 3x): states saved at frame 600 (the boot notice), 2500 (the tutorial battle), 4000 (its
result screen), 4600 (walking the dungeon between the battles) and 5500 (the second battle, Bufu being cast),
34-43 MB each. A run from each state, to 300 frames on,
dumped the same frames as a run that never saved (10 dumps per point, byte for byte) and the same sound (every
sample), and the runs that saved dumped the same frames and sound as the ones that never did. A state the software
renderer saved, loaded with the GPU renderer, goes on as the GPU run that never saved. Reset from the pause menu (a
hidden window, `PRM_MENU_AT`/`PRM_MENU_NAV`) at frame 200, then 450 frames: the same 22,559 svcs and 3,065 requests as
a fresh run of 450 frames; Save state and Load state there wrote and read `states/slot1.state`. With
`--skip-pictures` the frames after a load differ (the sound does not): its every-other counter is the frontend's and
starts again, so other pictures are skipped.
## Autosave

`[native] autosave` (default on; the pause menu's Settings, the launcher's SMT IV page). One more state,
`<save dir>/states/autosave.state`, apart from the slots and the game's save data (`src/ctr/autosave.h`,
`tools/personarm_ctr/autosaver.h`, tested by `unit_test_ctr_settings`); the pause menu's **Load autosave** (with its
age) loads it as Load state loads a slot, with the same checks.

- **When**: on a new map (at most once a minute, written as the map loads), after 5 minutes of play (paused time does
  not count; the count starts again after a load or Reset) and on quitting. A timed save waits up to 30 seconds for a
  moment where its pause does not show: a new map, a menu, a town or scene, or the pause menu.
- **A game in progress** (SMT IV and Apocalypse, both USA): from the first field walked or battle, through field menus, towns and scenes,
  until the hero dies. Not in the title menu, before New Game or Load Game, or in a new game before its first field or
  battle. After a game over nothing is written until the field or a battle is back, so the autosave from before it is
  kept. One gap: a game loaded straight into a town is not counted until its first field or battle (after a game over,
  the same).
- **The signs** (USA): the field object `0x447E28` (docs/SMT4_MAP_TOUR.md: its state and map), the battle object
  `0x49356C`, the hero's HP in the save block, `0x08291CBA` (0 at death; 1 on the title menu after a game over), and
  for towns and scenes the word `0x493570`, 0 from boot until the first battle.
- **The signs** (Apocalypse USA): field object `*0x581274` (+0x28 state, +0x30 map, +0x34 sub-map; 0x88-0x9D while a
  field loads the next map), battle object `0x5710D8`, HP `0x30CF933A`, and `0x5F0D60`, 0 from boot until the first
  field.
- **Other titles**: Japan counts the field and battles only (`0x448C98`, `0x49456C`, the same words found by matching
  the code that reads them in its `code.bin`, not checked in a running game). Apocalypse Europe has no autosave, and
  its pause menu and launcher page offer none: its words have not been found.
- **Cost**: about 15-30 ms on the frame for a 45-48 MB state (one desktop PC, GPU renderer at 3x): the GPU's pictures read back into
  memory and the machine copied, into a buffer allocated at start (allocating it inside the first save doubled that).
  Its CRC-32 and the file (`.tmp`, then a rename) are another thread's work. Copying the memory on four threads saved
  only about 4 ms, so it stays on one; less would need tracking which pages changed.
- **Runs**: headless and `--hidden` runs write it only with `PRM_AUTOSAVE` set.
- The launcher's backups leave it out, as Persona 2's.

## The host stack, movies on the GPU renderer, leaving a run

**The host stack.** Guest calls are C calls (the ABI above), so the game's call chains nest on the main thread's
stack, up to `RECOMP_DEPTH_LIMIT` (2,048) frames. Past it `CALL` unwinds every frame (`EXIT_UNWIND`) and the run
loop goes on from r15 on a fresh stack: the limit already fails gracefully, as long as the stack holds 2,048 frames.
TinyCC's frames in SMT IV's library are 416 bytes at the median and up to 4,080 (every prologue's `sub rsp`), so
8 MiB at worst. Measured in the first battle (the owner's save, Load Game, `scripts/b1.txt`, 7,000 frames, GPU
renderer): calls 814 deep at most (sampled where the code calls the host), 1.3 MiB of stack: Windows' default 1 MiB
overflowed there, Linux's and macOS's 8 MiB hold today's depth but not the worst case. So the emulation stays on the
main thread (SDL's video and events need it, and the GPU renderer records from inside a frame) with 64 MiB there on
every OS: linked on Windows (`/STACK`) and macOS (`-stack_size`), and on Linux the soft stack limit raised at the
start of `run` (`main.cpp`, `GrowStack`; Linux grows the main thread's stack up to the limit as it stands when it
grows). In WSL Linux (Ubuntu, gcc 15, the library prepared there with the same hints) the battle runs the same: 814
deep, 1.3 MiB; with the soft limit at 1 MiB it passes (raised at the start), with the hard limit at 1 MiB it crashes
as Windows did, and `run` says on stderr that the limit could not be raised.

**Movies on the GPU renderer.** Each movie seen so far, headless from a New Game with `--fixed-clock`, frames dumped
along the way and the sound written with `--dump-audio`, software against GPU 1x and 4x (the owner's PC, in use for
a game meanwhile, so the times are a few ms either way):

| movie | frames | software ms/frame | GPU 1x | GPU 4x | pictures against software | readbacks (before -> after) |
|---|---|---|---|---|---|---|
| title logos | 1,000-1,600 | 190 | 8.0 | 12.1 | same up to rounding (PSNR 42 / 39 dB at 1x / 4x, the 3D title) | 113 -> 10 |
| after the name | 7,000-9,800 | 97 | 21 | 18 | the movie identical (PSNR 99 dB, 7,200-9,000) | 1,036 -> 18 |
| the opening, credits over the castle | 19,500-25,000 | 22 | 27 | 23 | identical to 24,500 | 12 |

The sound is the same bytes on all three (the renderer does not touch it): no gaps beyond the movies' own pauses, no
jumps out of proportion with the music around them; the opening's music reaches full scale and clips 176 samples in
92 seconds, the same in software. What is left of a movie's time is the game's own decoder: about 22 ms of game code
per picture in the opening against 3 ms of GPU, the same on either renderer.

The readbacks were SMT IV clearing a 160-row band of its 480x400 buffer (black, for the bottom screen) under each
movie picture, then sending that band on: a fill of part of a GPU buffer read the whole buffer back first, a stall
each picture. A band of whole rows is now filled on the GPU too (a blit through the scissor), and memory's copy of it
counts as current, so sending it on reads nothing back (`PicaGpu::Fill`, `Surface::synced_from/to`;
`unit_test_ctr_gpu_renderer` checks it against the software's bytes).

**Leaving a run.** The sound's teardown (`audio_out.h`) quits SDL's audio alone, not SDL as a whole, so the window
and the GPU renderer free their own things in any order: a run that stops early with its window open no longer has
it closed under it. `unit_test_ctr_teardown` closes the two in both orders on SDL's dummy drivers (no game data;
built with `PRM_WITH_SDL3=ON`, which CI's test jobs do not use yet, like the other SDL tests). `tools/ctr_exit_test.sh` drives the in-game menu (`PRM_MENU_AT` / `PRM_MENU_NAV`, docs/SETTINGS.md) with the
game: Back to the launcher (exit 0), Quit with `PRM_LAUNCHER=1` (3), Quit without it (0) and the end of `--frames`
(0), hidden window, GPU renderer, sound on through SDL's dummy driver. All four pass on a Debug build (the debug CRT,
whose reports a debug `personarm_ctr` sends to stderr instead of a dialog); with the double free of PR 186 put back,
all four crash.

## Movies at full speed

**Where a movie's time went.** Timers around each part of a frame (headless, `--fixed-clock --mute`, GPU renderer,
the movie after the name, frames 7,200-9,000, owner's PC): 21 ms of game code, 3 ms of GPU, 1.5 ms of y2r, 0.1 ms
in the interpreter (3,000 instructions a frame, budget tails: not worth hints) and about nothing in gsp, dsp and fs.
The game code is two threads that run 4.2 of the frame's 4.5 million cycles:

- the main thread (priority 48), 0.9 million instructions a frame: the pixel work (`uhadd8`, `uqsub8`, `sel` and the
  rest, a third of its time in `media_parallel` alone) and the y2r calls;
- the movie player's thread (priority 49, the lowest), 3.3 million: its loop at `0x0034FDA4` waits on a light event
  the player leaves signalled, so it calls the player's update (`0x003513DC`) back to back and takes every cycle the
  others leave, as on the console. Much of that is polling, but there is no svc in the loop to skip from: capped at
  2 million cycles a frame it already shows one picture late, so only faster code makes it cheaper.

A sampling profile put no single place above 12% of that thread: TinyCC's code is slow everywhere, 5.4 ns a guest
instruction. Each named variable lives in memory, so the recompiler's one-instruction blocks were a chain of stores
and loads each waiting on the one before.

**What changed.**

- `prepare` simplifies the generated C before compiling it (`SimplifyGeneratedC`, prepare.cpp): in a block made only
  of `uint32_t` temporaries, plain assignments and guest stores, a temporary used once (or a register or constant)
  goes into the statement that uses it, so `{ uint32_t b = 0x10u; uint32_t a = reg0_; uint32_t r = a + b; reg0_ = r; }`
  becomes `reg0_ = ((uint32_t)(reg0_ + 0x10u));`. A temporary is not moved past an assignment to what it reads, and
  one with side effects (a guest load) only into the next statement with nothing else with side effects in
  between, so the order of loads, stores and faults stays as written. Any other block is left as it is.
- A load or store whose address has no side effects uses `mem_read32_p` and the rest (recomp.h), which read the
  address again where they need it instead of keeping it in a variable.
- `media_parallel` and `media_select` are macros: the generated code names the operation with constants, so the
  word form is picked while compiling instead of a call that tests them.
- y2r reads its planes straight into place (no `push_back` per byte) and converts row by row.

The library is 183 MB instead of 209, compiles in the same 28 s, and the cache key changes once (`simplified 2`).
`unit_test_ctr` checks the rewrite's output and compiles blocks of each kind with libtcc and runs them.

**Measured** (owner's PC with another agent's game runs going, so a few ms either way; each scene from a save state
at its start, ms per frame over the scene with `time:`, before = v0.4.1's runtime and library):

| scene | frames | GPU renderer before / after | game code | software before / after | game code |
|---|---|---|---|---|---|
| title logos | 950-1,600 | 9.5 / 13.2 (GPU-bound, noise) | 2.2 -> 1.4 | 27.2 / 24.9 | 1.7 -> 1.2 |
| the movie after the name | 6,950-9,050 | 28.5 / **17.3** | 23.2 -> 12.6 | 19.4 / **12.6** | 15.8 -> 9.4 |
| the opening | 19,400-24,550 | 24.2 / **14.8** | 19.0 -> 11.1 | 21.7 / **15.6** | 17.6 -> 11.6 |

On a quieter run of the same build the opening took 12.1 ms a frame (GPU) and the movie after the name 13.9: both
movies now run at 60 frames a second with room for the window. In every pair the sound is the same bytes and the
dumped frames are identical; the story tour reaches every goal on both renderers (GPU 3x: newgame 100 fps,
battle1 126, battle2 156, reload 216; software: 36, 28, 28, 51).

Not done: skipping the player thread's polling (above); a better compiler for the hot functions, as none is
installed on a player's PC; rotation in y2r, still not asked for.

## The story tour and known issues on the way

`tools/smt4_tour/smt4_tour.py` plays the steps of `tools/smt4_tour/steps.json` headless and muted with
`--fixed-clock`, each from an empty save, from the owner's save before the tutorial battle, or from the save an
earlier step made with the game's own save menu, and checks each step's goals with colour probes at known frames
(`--record` stores what a run shows; check its frames by eye first). It reports per step: reached, fps,
instructions interpreted, GPU commands not implemented, a `stopped:` line (an unimplemented call or a fault),
crashes and hangs. The scripts are button timelines (`tools/smt4_tour/scripts/`); saves and frames stay in
`--out`. The game image is needed, so the tour is not in CI.

    python tools/smt4_tour/smt4_tour.py --exe <build>/personarm_ctr.exe --image "<SMT IV (USA)>.3ds" \
        --native <smt4.dll> --save <the owner's save dir> --out <folder outside the repo> [--renderer software] [--quick]

`--quick` draws only the frames just before each probe (the developer hook `PRM_CTR_DRAW`): about 4x faster, but
fps is not the real speed and a screen that keeps an old picture (the field menu's top screen shows the field
behind its tiles) shows black there.

A probe without a box reads the guest's memory at its frame (`PRM_CTR_DUMPMEM`) instead of a colour: the field's
state (0x15 walking, none in a battle: the field object at `0x447E28` is gone), map and sub (+0x2C / +0x30), and the
player's position within a radius (x, z of the camera's target at `0x49F170` / `0x49F178`; the camera itself is at
`0x49F164` / `0x49F16C`; found by diffing dumps taken while walking).

**Walking scripts** come from `tools/smt4_tour/nav.py`: from a state in the field it walks toward points in closed
loop, 40 frames a round (load the state, hold the circle pad, save a state, read memory), along the shortest path on
the area's floor taken from its collision file (`map/mNNN/aNNN_SS.col`, from `personarm_ctr extract --romfs`:
vertices, normals, quads and triangles; floors face up, walls are the vertical polygons over 80 units tall, kept two
cells of 25 units away). The pad is camera-relative, so each round turns the wanted direction by the camera's.
Events (Hope's calls) get A every 20 frames, battles Talk with `--talk`. Every input is written with its frame, and
since `--fixed-clock` runs repeat, the lines played from the same start walk the same way: the steps below were made
so, and their memory probes pass from the game save as they did in the closed loop. About 6 s a round.

| step | from | what it does | goal frames | GPU 3x fps | software fps |
|---|---|---|---|---|---|
| newgame | empty save | New Game to the capital (docs above) | 30,000 | 97 | 30 |
| battle1 | owner's save | Load Game; the tutorial battle won (~4,000); the field menu: Skill, Item, Stock, Equip, Status, Quest, Burroughs; Save over slot 1 (~6,300) | 6,450 | 61 | 29 |
| battle2 | battle1's save | Load Game; a battle at ~2,250; Talk to the Centaur, which joins (~4,350); battle won (~5,400); Healing Water from the Item menu, Stock, Save (~8,600) | 8,700 | 102 | 25 |
| reload | battle2's save | Load Game: the field with the Centaur in the party (~1,500) | 1,600 | 132 | 43 |
| naraku | battle2's save | Load Game; walk Naraku's 1st stratum north and round the upper ring (memory: at (980, -1073) at 1,901); Hope calls (~2,020): the zone west is beyond the training area; A through it, the game walks Flynn back to (240, -1350) (~2,430) | 2,700 | 131-162 | 36 |
| talk | battle2's save | Load Game; walk north and east; a Gryphon strikes first (~1,942); Talk and A through its questions and its demand for an item; it leaves a gift instead of joining (a demon above the hero's level does not join); the field again at (1282, -823) (~4,230) | 4,300 | 57-108 | 23 |

Every step reaches its goals on both renderers (the GPU renderer at 3x; the ranges are runs on the owner's PC while
it was in use). No unimplemented service call and no `stopped:` line on the way. The battles, menus, walks and
Hope's call run all in generated code (0 instructions interpreted); the movie of New Game interprets 9.9 million.

**Not steps of the tour.** The west of the stratum is closed by Hope's call (the `naraku` step) until the story opens
it; how far the story was played is below ("Played further"). A warp to the overworld (map 41) from Naraku loads its
streets but leaves Flynn on the Naraku camera and below the ground even with his position poked
(`0x4BCCEC`..`0x4BCD18`, four copies): not a story step, left out. The map tour (docs/SMT4_MAP_TOUR.md) loads every
field area, overworld included, without playing there.

Seen on the way, the same on both renderers: the demons walking the field are drawn as blocks of cyan and white
noise. That is the game's look: `--dump-textures` in a battle shows the field symbol's texture (ETC1A4, 128x128) is
itself an atlas of cyan and white blocks, decoded with clean edges, and the Centaur's portrait (ETC1A4, 256x256) a
clean teal picture. The beach dream (the owner's slot 2, frame ~18,900) is blocky for the same reason: its background
texture (ETC1, 512x256) has the blocks in it.

**Further, from the owner's state on Naraku's 1st stratum** (Training I and II done, the Final Training Exercise:
"an item hidden on the 2nd stratum, back to Aquila Statue Plaza"): the doors with a red "!" (west of the central
ring, west of the hub at (-722, 1584)) say "The door is locked"; the west corridor ends at a "!" on the floor at
(-1492, -1608). The way down is the stairs north of the west corridor: from (-500, -1580) north to (-450, -2400),
round the top to (190, -2594), where the game loads the 2nd stratum (`m010_03`, "Naraku - 2nd Stratum", ~250 frames,
arriving at (-1500, -4950)). There, south along the corridor to a door at (-2550, -2020) ("Enter"), into the south
room; field battles on the way are won with A. The floor map misses the stairs and the stairs' room, so those
stretches are walked with `nav.py --direct`.

**Played further** (USA, headless, `--fixed-clock`, GPU renderer; the software one compared where said). Played step
by step with `personarm_ctr run ... --console` and `tools/smt4_tour/console.py`: one run stays alive and takes `input
<script line>`, `run N` (draws only its last 12 frames), `runall N`, `shot`, `state`, `load`, `mem`, `poke` and `quit`
on stdin, so a walk costs no process start or save state per round, as `nav.py` does; its log is an `--input-script`.
The party's HP was topped up by memory pokes from the 2nd stratum on (to 900 in the boss fights), and the items of two
delivery quests were poked in: this checks the runtime, not the game's balance.

- **Save and load**: Burroughs' Save over slot 1 and into a new slot, a new process, Load Game: the same picture, map,
  position, Macca, experience, level and party. The save blocks differ in the play time's
  counters, and slot 1's also in working data past 0x24F00.
- **Shop** (B's Apothecary): a relic appraised (+282 Macca), two Healing Water bought (-50 each), a Medicine sold (+25);
  the Macca and the item counts follow.
- **Final Training Exercise**: the item is in a chest over the 2nd stratum's south room: from the ledge at (-2063, -154)
  look up (UP), climb (A), chest at (-744, 40). Back at the plaza the quest ends; then the roof with its movie, the
  dreams, the next day and K's Tavern.
- **Fusion**: Burroughs' app opens once K's Tavern is open and Naraku is entered again. Centaur and Napaea become an
  Angel, the whole animation drawn.
- **The first boss, Orthrus** (challenge quest): the pink noise at (533, -3863) on the 2nd stratum, struck with X. The
  reward comes in the field after the fight. A lost fight goes to Charon, who brings the party back.
- **The deliveries** in K's Tavern, then the quest "A Missing Fellow Samurai". On the 3rd stratum the way past the place
  where two Samurai stopped the party before now leads through a portal into the first Domain (map 24, 2), a maze of
  500-unit cells from (750, 750) to the door at (818, 4150).
- **The Domain's boss, Alraune**, behind that door: beaten, the missing Samurai found, the reward received (Macca 3480),
  and out on the 3rd stratum again.
- **On to the next chapter**: back up to the plaza; the Barracks' bed starts "Let's Eat Breakfast!" (Castle City's bakery,
  then Lake Mikado), the next night the fire at Kiccigiorgi. Its forest (maps 13, 1 and 13, 2): the boss at the east
  end, then the south-west exit, growths cut with X, and an event at the north-east end of the Depths; the desert dream
  (walk +x), the quest's reward, the second dreams, the emergency meeting in the plaza and the scene at K's
  blackboard about the Black Samurai. In the forest's battles the hero's strength was
  poked to 900 too, and dead demons were revived.

Two bugs met and fixed: white dots over the shop's lower-screen panels on the software renderer (a flat triangle's depth
was off by a bit here and there, so what is drawn at the same depth failed "equal"), and a black box around a dying boss
on both renderers. For that effect the game draws the boss into a buffer cleared to opaque black, then cuts the
background out with a quad that writes alpha alone, by min with the source times zero. A host GPU's min and max ignore
the blend factors, and so did both renderers; the PICA's must count them, or that quad would do nothing (read from the
game's own use, not measured on a console).

No unimplemented GPU command and no `stopped:` line on the way. All frames drawn, 600 frames on the GPU renderer and 200
on the software one, on the owner's PC while other work ran on it: the shop 434 / 109 fps, the fusion's animation
187 / 29, the 2nd stratum 153 / 35, the Domain 142 / 21, with 0 instructions interpreted in all four.
The roof's movie, just before the first dreams, interpreted 1,930,358 instructions, all the story's until there but one.
1.16 million of them were `RunCode`'s fault: a block longer than what a slice had left after running over once
(`kOverrun`) went to the interpreter; now it waits for the next slice, and the same inputs interpret 768,603. Those left
(about 400 a frame) are the movie decoder's hand-written calls, `add lr, pc, #4` and a conditional branch: the return
address is in the middle of a function, where the generated code has no block to enter, and 3dsrecomp drops a hint inside
a function it already found (`build::new_functions`), so preparing again with the hints cannot help.

**Further still: from the blackboard to Tokyo** (played the same way: HP and strength poked to 900 in the battles, the
party healed and dead demons revived in the field). The quest "Capture the Black Samurai" opens the way below
the 3rd stratum: (10,5), (10,6), the Minotaur in (10,7), the first Terminal in (10,8) with its on-screen keyboard (buttons
and touch), the scaffolding (10,9), Medusa in (10,10), the lift, and out of the tower onto the overworld; then Ueno on
foot (6,1), its underground (6,5)-(6,7), the hunters' bar with the quest "Pealaidh Extermination", and Shinobazu Pond
(6,4), where Pealaidh waits at the boathouse. That fight was tried and lost (Flynn alone, killed at once by Mudo whatever his HP),
so nothing after it was played. No stop, no unimplemented GPU command.

- **Two movies**, each with its sound from beginning to end and as long as its picture (every frame drawn, `--dump-audio`): the
  first sight of Tokyo behind the scaffolding's door (about 63 s) and the way out of the tower (about 42 s).
- **Save and load in Tokyo**: saved, loaded in a new process: the same place, player and items.
- **Pictures**: GPU and software renderer compared at nine places from the Minotaur's hall to Pealaidh's fight, the overworld included: the same.

Two faults fixed on the way. A save state loaded where the title's save data folder did not exist (another PC, a cleared
folder) left the game's own Save saying "Save complete" with nothing written: `LoadState` makes the folder again. And a
`--console`, `--hidden` or windowless `--input-script` run read the controllers plugged into the PC on top of its script,
so somebody else's play could press buttons in it: those runs no longer open them.

**Half an hour in one process**: 111,448 frames (31 minutes at 60 a second) of walking laps of the 1st stratum and
fighting what came, every frame drawn on the GPU renderer, the party only healed. No stop. The process's private memory
stayed between 634 and 722 MB after the first 3,000 frames and ended at 645; its working set went from 367 to 413 MB, the
last step at frame 48,000. 3,000-frame averages were 8.5-13.6 ms a frame, the first third's mean 11.9 and the last's
10.2; the slowest single frame, near the start, took 234 ms.

Measured there (USA, `--fixed-clock`, 600 frames, the owner's PC while other runs used the GPU): GPU renderer 3x
109-133 fps (1st stratum, 2nd stratum, a battle), software 18-35 fps. A run with the GPU renderer now starts in
about 1 s instead of 24 s (the D3D12 shaders are built with the program, docs/GPU_RENDERER.md).

Known issues on the way (repro: step or tour command, frame):

- **Stack overflow in the first battle on `main`** (exit 0xC00000FD): `battle1`, frame ~2,400-2,700, any build of
  `main` at 80f381d. The game's recompiled calls nest deeper than Windows' 1 MiB default stack. Fixed on
  `fix/ctr-battle-freeze` (64 MiB host stack, `tools/CMakeLists.txt`), not merged yet; the tour's builds link with
  `-DCMAKE_EXE_LINKER_FLAGS=/STACK:67108864` until then.
- **The texture cache frees textures still bound** (host access violation, both renderers): after about 10-20 map
  changes in one run. `smt4_map_tour.py --areas 5:1-6,5:8-11,6:1 --pass sw` crashes at the 11th warp (`m006_01`,
  frame ~4,330), every time. An AddressSanitizer build shows a heap use after free: `Pica::Bind`
  (`src/ctr/gpu/pica.cpp`) clears the whole cache when it holds 256 entries, and a draw binds its texture units one
  after the other (`Rasterize`, and `pica_gpu.cpp`'s draw): when unit 1 or 2 clears it, unit 0's texels are freed
  and then sampled (`Pica::Sample`, pica.cpp:480) or uploaded. A player who walks through many doors in one session
  meets it too. Fix: evict before a draw binds its units (at most 3 new entries a draw), not inside `Bind`.
- **Fault after warping to `m004_06` and `m018_06`** (`stopped in main: read of unmapped or read-only 0x00000000
  (lr 0x001063A0)`), both renderers, every time: the map tour's warp, 230 frames after it. Probably the warp's doing
  (the area's script expects story state a door sets up), not the runtime's; to look at when the story gets there.
- **`m036_03` is one flat white picture** after a warp, and warps after it are not taken; maps 42 and 43 (the
  overworld's `map/L002`, `L003`) show the same picture as 41: the warp may need another field for them.
- **Shadows** (docs/CTR_GPU.md, "Shadows and cube maps"): every 3D area draws shadow passes and samples shadow
  textures (the hero's self-shadow). Before they were drawn, the map tour counted 295,899-873,705 commands not
  implemented per 20 areas on the software renderer and 1,761-5,310 on the GPU renderer; now 0 on both, in every
  area and in `battle1` / `battle2` (17,672 and 19,578 before on the GPU renderer). The two renderers' frames agree as
  before (largest difference 3.45, `m031_03`); the title and the battle scenes draw the same pictures as before.
  Mipmaps and the min filter are read since (docs/CTR_GPU.md, "Mipmaps and the min filter").

## Runtime layout (`src/ctr/`)

Reuses the PS1 host layer: `src/host` (SDL window, settings, the main loop), `src/rendering` (the SDL_gpu device,
present, scaling, screenshots), `src/audio` (SDL audio stream), `src/input` (keyboard and gamepad profiles),
`src/core` (logger, save manager, state io). New code, with what Zakuro has for the same job (Rust lines) as a size
hint:

| File / folder | What | Zakuro |
|---|---|---|
| `cartridge.*` (exists) | NCSD/NCCH/exheader/ExeFS/RomFS reader | - |
| `prepare.*` (exists) | first-PLAY pipeline, changed as above | - |
| `code.*` | loads the DLL, its tables, `lookup` (binary search + direct-mapped cache), origins hashing, the run loop | 315 |
| `memory.*` | the guest address space: FCRAM (128 MiB backing, 64 MiB to the application), VRAM 6 MiB at `0x1F000000`, DSP RAM, the config and shared pages (`0x1FF80000`, `0x1FF81000`), TLS; heap at `0x08000000`, linear heap at `0x14000000` (kernel 2.32); the two page tables (2 x 8 MiB of pointers); null pages where the host must see accesses | 1,556 |
| `loader.*` | `.code` into text/rodata/data/BSS per the exheader, stack top `0x10000000`, the main thread (priority 48), its TLS, start at the entry | 573 |
| `runtime/interpreter.*` (exists) | ARMv6K ARM + Thumb + VFPv2 interpreter on the same `Context` | 5,145 |
| `kernel/` | handles (512), threads with priorities and budget-based switching, events, mutexes, semaphores, timers, address arbiters, shared memory blocks, ports and sessions, `ControlMemory`, the svc table (20 svcs to the title screen; the exheader allows 51; Zakuro has 41) | 2,815 |
| `services/` | `srv:` and IPC (the command buffer at TLS + `0x80`, translate parameters: handles, buffers, static buffers), then each service | 13,554 in all |
| `gpu/` | `gsp::Gpu` (shared-memory command queue, interrupts as events, framebuffer info), PICA200 (command lists, registers, vertex loading, vertex shaders, TEV, blending, textures, display transfers) on SDL_gpu | 789 + 28,162 |
| `audio/` | `dsp::DSP` HLE: the pipes in shared memory, 24 voices, ADPCM/PCM, mixer, AAC; out through `src/audio` | 2,596 |
| `services/fs.*` | `fs:USER`: RomFS from the player's image through `cartridge` (read-only), save data and extdata in the save folder | 1,616 |
| `services/hid.*` | `hid:USER` shared memory (pad, touch) from `src/input` | 449 |

**Services.** In the order SMT IV needs them, from the trace: `srv:`, `APT:U` (start-up, AppletUtility 0x004B, the
shared font), `fs:USER` (RomFS, save archive), `gsp::Gpu`, `hid:USER`, `dsp::DSP`, `cfg:u`
(language, region, model), `ptm:u`, `ndm:u`, `ac:u` (not connected), `am:app` and `nim:aoc` (no DLC, no network).
Later in the game, possibly `y2r:u` (movies, YUV to RGB), `frd:u`, `boss:U`, `cecd:u`; a trace of each part of the
game tells. The development ports `$hioFIO`/`$hostio*`, `pxi:dev`, `mic:u`, `cam:u`, `http:C`, `ssl:C`, `soc:U`,
`nwm::UDS`, `dlp:*`, `news:u`, `ir:USER`, `ldr:ro` (no CRO) need nothing or a "not available" answer.

**GPU.** The PICA200 runs programmable vertex (and geometry) shaders, then a fixed-function fragment pipeline (six TEV
combiner stages, fog, fragment lighting). On SDL_gpu, where our shaders are compiled at build time (HLSL to DXBC /
SPIR-V, `cmake/gpu_spirv.cmake`): vertex shaders first run on the CPU (an interpreter of the PICA shader bytecode,
simple and exact), and the fragment side is one "uber" shader that reads the TEV, fog and blend state from a uniform
buffer, compiled once with the program. Render targets live in a cache keyed by address and format, display transfers
copy them to the two screens, and `src/rendering` presents them with the layouts the launcher already offers (Screens,
Internal resolution, widescreen shape). Shaders generated per game state, at run time, are a later optimisation.

## Migration: the game keeps working at every step

The launcher keeps running SMT IV on Zakuro until milestone 5. Our runtime is a developer run (`personarm_ctr run
<image> --native <library> --frames N`) until then, and Zakuro stays the reference: the same image, the same DLL, the same inputs.

- **Traces.** Zakuro logs every svc (`RUST_LOG=zakuro_core=trace`: `svc 0xNN r0..r3 @pc`) and every service command
  (`IPC <service> cmd 0xNNNN`). Ours writes the same lines with `--trace <file>`; `scripts/ctr-trace-summary.sh` sums
  each, and `scripts/ctr-trace-diff.sh` compares the two runs per thread and in order and names the first call that
  differs. The same
  idea as Persona 2's docs/TRACE_FORMAT.md.
- **Frames.** Both write both screens to PNG at given frames; the counts of draws, transfers and fills Zakuro prints
  after `--headless` are a first check.
- **Memory.** A hash of FCRAM at a frame; a difference points at the first wrong answer.

| # | Milestone | Done when | Rough size |
|---|---|---|---|
| 0 | **First PLAY without Rust, git or gcc**, still on Zakuro: prepare runs the prebuilt 3dsrecomp, compiles with libtcc into a DLL, and the release ships a prebuilt Zakuro program that loads it (`--recompiled`). Save the reference traces. | the launcher's first PLAY takes under a minute on the owner's PC; the release has no Rust project. **Done** (14-15.5 s, above; traces left to milestone 1) | `prepare.cpp`, release workflow; days |
| 1 | **Title screen on our runtime:** `code`, `memory`, `loader`, the kernel for the 20 svcs, `srv:` + IPC, the 11 services (`dsp::DSP` silent, the small ones answering what Zakuro answers), `gsp::Gpu` and the PICA200 path the title screen draws with, presented through `src/rendering` | the title screen on screen; svc/IPC traces match Zakuro's for 600 frames. **First part done** (headless, above): the same services, commands and svc counts for 600 frames; the GPU and audio parts are next | 8-12k lines C++, the largest milestone |
| 2 | ARM interpreter (fallback, stale functions, `--interpreter`), checked instruction by instruction against the generated code, as 3dsrecomp's `verify` does against Zakuro's | the title screen in both modes, same frames. **First part done** (above): the interpreter, and the stock library runs the 600 frames | 4-5k lines |
| 3 | GPU for play: all TEV modes, fog, fragment lighting, texture formats (ETC1, A4, L4...), depth/stencil, the screen layouts, internal resolution, widescreen. Texture replacement reads the Citra/Azahar custom texture pack format (PNG files named by the texture hash, `pack.json`), so the community HD packs for SMT IV work when the player installs one; we never ship or download packs | new game to the first battle, frames close to Zakuro's | 8-12k lines |
| 4 | Audio: DSP voices, ADPCM, mixer, AAC if used, on `src/audio` | music and effects match | 2-3k lines |
| 5 | Saves (save data and extdata; a save made on Zakuro loads), settings and enhancements (the same overrides and patches), report a problem; the launcher switches to our runtime | every SMT IV setting works; a Zakuro save continues | ~2k lines |
| 6 | Remove Zakuro from the release and prepare; Linux checked in WSL | `check-release-files` lists no Zakuro or Rust game crate | small |

Milestone 0 is the owner's "no 15-minute wait" on its own, before any runtime code: the 9.6 s build above already runs
under Zakuro with the same frames.

## Licences

- **3dsrecomp** (MIT): we ship its binary (notice in `THIRD_PARTY_NOTICES.md`) and implement its ABI. A `recomp.h` of
  our own that keeps the layout is ours; whatever it copies from theirs keeps the MIT notice.
- **Zakuro** (MIT): may be read and adapted, its copyright and MIT notice kept in the adapted files and in
  `THIRD_PARTY_NOTICES.md`. Shipping its program in milestone 0 needs the same notice.
- **Azahar, Panda3DS**: GPL, compatible with our GPL-3.0-or-later (Azahar's files from Citra say GPL-2.0-or-later;
  check each file's header). Code may be adapted with its copyright notice and a line in `THIRD_PARTY_NOTICES.md`.
- **3dbrew.org**: documentation, not code; the reference for the memory map and every service command.
- **TinyCC** (LGPL-2.1): already shipped as a DLL for Persona 2, the same way.
- **MHForever**: not used.
- No third-party names in player-facing text (launcher, progress lines, errors): "the recompiler", "the runtime".

## Reproducing the measurements

Everything outside the repository, on `D:\PersonaRM-scratch\ctr\measure`:

```
# tcc.exe from our pinned TinyCC (the CMake build's _deps/tinycc-src), with gcc; then its include/ and
# lib/libtcc1.a as TinyCC's win32 build makes them (win32/include + include/*.h, the .def files, libtcc1.c,
# alloca*.S, chkstk.S, crt1*.c, dllcrt1.c, dllmain.c through `tcc -ar`)
gcc -O2 -DONE_SOURCE=1 -DTCC_TARGET_PE -DTCC_TARGET_X86_64 -I<build>/tools/tinycc_gen -I<src> <src>/tcc.c -o tcc.exe

# compile times (one line of summary each; -PerFile for the table)
scripts/ctr-compile-bench.ps1 -Src <port\code> -Out <objects> -Compiler tcc.exe -Flags '-B<tccdir>','-w','-include','scripts\ctr-tcc-shim.h' -Jobs 12
scripts/ctr-compile-bench.ps1 -Src <port\code> -Out <objects> -Compiler gcc -Child cc1 -Flags '-O2','-ffp-contract=off','-fno-math-errno','-w' -Jobs 11
tcc -B<tccdir> -shared <objects>\*.o -o smt4.dll

# speed, with APPDATA and LOCALAPPDATA pointing at a scratch folder
zakuro <image> --recompiled smt4.dll --data <scratch> --mute --headless 3600

# what the game asks for
RUST_LOG=zakuro_core=trace zakuro <image> --recompiled smt4.dll --data <scratch> --mute --headless 600 > trace.log 2>&1
scripts/ctr-trace-summary.sh trace.log
```
