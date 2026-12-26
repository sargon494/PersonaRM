# SMT IV map tour: every field area on Native without playing

The Persona 2 map tour (docs/MAP_TOUR.md) for Shin Megami Tensei IV on our 3DS runtime: from one game save in a
field, the tour makes the game change map to each field area in turn, captures a frame with the software renderer
and one with the GPU renderer, flags suspicious frames and writes a contact sheet.

No game data is in this document or in the repository: only addresses and how to run the tour. Frames, saves and
the sheet stay in a folder outside the repo.

## How the game changes map (USA, v1.0)

Found in our own runs: the RomFS reads of a run's `--trace` show which files an area loads
(`map/m010/m010_02.bam`, `a010_02.col`, `m010.bf`, ...), the format strings next to the code that builds those
paths, and memory dumps of the runtime (`PRM_CTR_DUMPMEM`, below) at known frames.

| What | Where | Evidence |
|---|---|---|
| Map model loader | `0x1D2E24(map, sub)` | stores map and sub in the loader's block (`*0x4474D8`, +4 / +6), state 0, request 1; its state machine builds `map/m%03d/m%03d_%02d.bam` at `0x208264` (`map/L%03d/...` for maps 0x29..0x2B, the overworld) |
| Field object | the word at `0x447E28` | the field's state machine (`0x1B7E90`: `ldr r0,[r4,#0x24]; cmp r0,#0x72; ldrlo pc,[pc,r0,lsl #2]`) |
| Field state | object +0x24 | 0x15 while walking; 0x54 tears the area down, 0x55..0x57 load the next one; 0x57 calls the loader with +0x2C / +0x30 |
| Next map / sub | object +0x2C / +0x30 (words) | hold 10 / 2 on Naraku's first stratum (`m010_02`) |

The warp: write the map and sub into +0x2C / +0x30 and 0x54 into +0x24 while the field is up. The game fades
the area out, loads the new one (model, collision, script, sky) and the player can walk there; the player keeps
the old position, so the camera may face a wall or the edge of the area. The areas are the `map/mNNN/mNNN_SS.bam`
files of the RomFS (166) and the three overworld maps 41..43.

## The runtime's developer hooks

`src/ctr/runtime/kernel.cpp`, read from the environment, off when unset; not a player feature:

- `PRM_CTR_POKE="ADDR:SIZE=VALUE@FRAME[-END];..."` writes VALUE (1, 2 or 4 bytes, hex) at the start of frames
  FRAME..END; `ADDR` may be `*BASE+OFF`, the word at BASE plus OFF (the field object above).
- `PRM_CTR_DUMPMEM="FRAME=path;..."` writes every mapped page below 0x20000000 as (u32 address, 4096 bytes).

## Running it

    python tools/smt4_map_tour/smt4_map_tour.py --exe <build>/personarm_ctr.exe \
        --image "<SMT IV (USA)>.3ds" --native <prepared smt4.dll> --save <save dir> --out <folder outside the repo> \
        [--areas 10:1-10,41:1] [--pass both|sw|gpu] [--chain 20] [--resolution 3]

`--save` is a `--save-dir` whose first game slot is in a field (any save after the tutorial starts; the tour
copies it, the original is never written). Each game run is headless and muted: Load Game, slot 1, then a warp
every 240 frames for `--chain` areas, a frame captured 230 frames after each warp. When a run crashes or hangs,
the area it was warping to is flagged and the next run starts from the area after it. `--report-only` redoes the
flags and the sheet from the captured frames.

Flags: black or one colour, the same picture as the area before (warp not taken), the GPU frame far from the
software one (mean luma difference of 4x smaller frames over `--diff`, default 20), a crash or a hang. The run
summaries (GPU "not implemented" counts, `stopped:` lines) are kept per run in `log_sw.txt` / `log_gpu.txt` and
in `results.json`.

## Results

See "Known issues on the way" in docs/CTR_RUNTIME.md for what the tour found.
