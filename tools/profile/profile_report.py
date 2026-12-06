#!/usr/bin/env python3
"""Per-scene tables from a PRM_PROFILE sample file (docs/STEP5_PROFILE.md).

  python tools/profile/profile_report.py <samples.txt> --game ep|is --scene "field:18840-19260" [--scene ...]
         [--libmap <libmap.tsv>]

Each sample is the emulation thread's stack (innermost first). Its *bucket* is the innermost frame that is
not neutral (C runtime, std:: glue): an emulated device, the interpreter, the native-code runtime, host
work, or generated guest code (split into PsyQ library and game code by guest address). Its *guest
function* is the innermost generated frame: the guest routine on whose behalf the time was spent,
hardware it drove included.

--libmap: extra "<module>\t<start hex>\t<end hex>\t<library>" rows (e.g. IS functions found by
signature, see libmatch.py); they win over the built-in EP ranges.
"""
import argparse
import collections
import re
import sys

# EP JP disc 1 resident (SLPS-02785). Ranges from the local function catalogue (Ghidra pass, register
# and string evidence; docs/research/FUNCTION_CATALOG.md, boundaries probable), refined where noted.
EP_RESIDENT_LIBS = [
    (0x80036000, 0x80042890, "libsnd/libspu"),
    (0x80042890, 0x80042F4C, "crt0/libc"),
    (0x80042F4C, 0x80043284, "libetc"),
    (0x80043284, 0x800453E0, "libpad"),
    (0x800453E0, 0x80046400, "libetc"),
    (0x80046400, 0x8004CC00, "libcd"),
    (0x8004CC00, 0x80055A88, "libgte/libc/libds"),
    (0x80055A88, 0x80057300, "libgpu"),
    (0x80057300, 0x800584BC, "libgpu/libgs"),
    (0x800584BC, 0x8005A94C, "libmcrd/libcard"),
    (0x8005A94C, 0x8005D2B4, "libapi"),
]

BUCKETS = [
    ("GPU emulation", r"Ps1Gpu|Rasteri|Widescreen2D|VramTextureHook|TextureOverride|ScaledRaster|GpuCommandLog"),
    ("SPU emulation", r"SpuEmulator|XaAdpcm|XaResampler|OnXaSector|Vag"),
    ("CD-ROM + disc image", r"CdRom|DiscReader|SectorSource|chd_|huf_|lzma|Lzma|flac|FLAC|zlib|inflate|FileRedirect|Bzip"),
    ("MDEC emulation", r"Mdec"),
    ("DMA", r"hw::Dma"),
    ("GTE", r"Gte::|recomp::Cop2"),
    ("interpreter", r"CpuContext"),
    ("HLE BIOS", r"Ps1BiosHle|MemoryCard|Engine::RunHle"),
    ("timers/IRQ/SIO/bus", r"TickTimers|TickJoy|ReadBus|WriteBus|ReadIo|WriteIo|SyncDevices|ScheduleDevices|NextDeviceEvent|"
                           r"TickDevices|NativeService|NativeRead|NativeWrite|UpdateIrq|RaiseIrq|JoyCtrl|PadButtons|RamDma"),
    ("native runtime", r"RunNative|CpuToNative|NativeToCpu|NativeExternal|recomp::|TryValidate|WakeWrite|RetireAt|SetLive|"
                       r"Retire|NativeCodeWrite|RunPatches|OnRamRangeWritten"),
    ("host (frame, present)", r"."),
]
NEUTRAL = re.compile(r"^x |^h (std::|memcpy|memset|memmove|operator new|operator delete|_Func_impl|__|malloc|free)")


def lib_of(module, guest, game, extra):
    for m, lo, hi, lib in extra:
        if m == module and lo <= guest < hi:
            return lib
    if game == "ep" and module == "resident":
        for lo, hi, lib in EP_RESIDENT_LIBS:
            if lo <= guest < hi:
                return lib
    return None


def bucket_of(stack, game, extra):
    for lab in stack:
        if NEUTRAL.match(lab):
            continue
        if lab.startswith("g "):
            _, mod, addr = lab.split()
            lib = lib_of(mod, int(addr, 16), game, extra)
            return f"guest: PsyQ {lib}" if lib else "guest: game code"
        for name, rx in BUCKETS:
            if re.search(rx, lab[2:]):
                return name
    return "host (frame, present)"


def load(path):
    samples = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            if line.startswith("#"):
                continue
            parts = line.rstrip("\n").split("\t")
            stack = []
            for lab in parts[2:]:  # consecutive duplicates come from wrapper relabelling
                if not stack or stack[-1] != lab:
                    stack.append(lab)
            samples.append((int(parts[0]), int(parts[1]), stack))
    return samples


def scene_table(name, lo, hi, samples, game, extra, top):
    sel = [s for s in samples if lo <= s[0] < hi]
    if len(sel) < 2:
        return f"### {name} (f{lo}-{hi}): no samples\n"
    wall_ms = (sel[-1][1] - sel[0][1]) / 1000.0
    frames = max(1, sel[-1][0] - sel[0][0])
    per = wall_ms / frames
    n = len(sel)
    buckets = collections.Counter(bucket_of(s[2], game, extra) for s in sel)
    fn_incl, fn_self = collections.Counter(), collections.Counter()
    for s in sel:
        g = next((lab for lab in s[2] if lab.startswith("g ")), None)
        if g:
            fn_incl[g] += 1
            if bucket_of(s[2], game, extra).startswith("guest"):
                fn_self[g] += 1
    out = [f"### {name} (f{lo}-{hi}): {per:.2f} ms per emulated frame ({n} samples)\n",
           "| bucket | ms/frame | % |", "|---|---:|---:|"]
    for b, c in buckets.most_common():
        out.append(f"| {b} | {per * c / n:.2f} | {100.0 * c / n:.1f} |")
    out += ["", "Top guest functions by self time (their own native code; *incl.* adds the device work that caught up "
            "while they ran, which lazily-synced devices make a matter of timing, not of cause):", "",
            "| guest function | module | library | self ms/frame | self % | incl. % |", "|---|---|---|---:|---:|---:|"]
    for g, c in fn_self.most_common(top):
        _, mod, addr = g.split()
        lib = lib_of(mod, int(addr, 16), game, extra) or "game"
        out.append(f"| {addr} | {mod} | {lib} | {per * c / n:.2f} | {100.0 * c / n:.1f} | {100.0 * fn_incl[g] / n:.1f} |")
    return "\n".join(out) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("samples")
    ap.add_argument("--game", choices=["ep", "is"], required=True)
    ap.add_argument("--scene", action="append", default=[], help="name:from-to (emulated frames)")
    ap.add_argument("--libmap")
    ap.add_argument("--top", type=int, default=15)
    a = ap.parse_args()
    extra = []
    if a.libmap:
        for line in open(a.libmap, encoding="utf-8"):
            if line.strip() and not line.startswith("#"):
                m, lo, hi, lib = line.rstrip("\n").split("\t")
                extra.append((m, int(lo, 16), int(hi, 16), lib))
    samples = load(a.samples)
    if not a.scene:
        a.scene = [f"whole run:{samples[0][0]}-{samples[-1][0] + 1}"]
    for sc in a.scene:
        name, rng = sc.rsplit(":", 1)
        lo, hi = (int(x) for x in rng.split("-"))
        sys.stdout.write(scene_table(name, lo, hi, samples, a.game, extra, a.top) + "\n")


if __name__ == "__main__":
    main()
