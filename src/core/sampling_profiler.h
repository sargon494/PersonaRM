#pragma once

// Developer profiler (docs/STEP5_PROFILE.md): with the environment variable PRM_PROFILE=<file> set, a
// thread samples the emulation thread's call stack about every 0.5 ms (a 250 us timer, rounded up by Windows) and, at Stop, writes one line per
// sample with the emulated frame and every frame of the stack resolved to a label:
//   g <module> <guest hex>   generated (recompiled) code: the guest function it translates
//   h <symbol>               PersonaRM itself (needs the .pdb next to the exe)
//   x <dll>                  anything else (driver, SDL, the C runtime)
// tools/profile/profile_report.py turns the file into the per-scene tables. Windows only; elsewhere and
// without PRM_PROFILE it does nothing.

#include <cstdint>
#include <functional>
#include <vector>

#include "recomp/runtime/recomp_runtime.h"

namespace personarm::prof {

/// Call on the emulation thread once the native modules are known. `frame` is read from the sampler
/// thread (racy by design: a sample may carry the frame number of its neighbour).
void StartFromEnv(const std::vector<const recomp::Module*>& modules, std::function<uint64_t()> frame);
/// Stops sampling and writes the file (no-op when not started).
void Stop();

}  // namespace personarm::prof
