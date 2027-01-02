// The autosave's file (docs/CTR_RUNTIME.md, "Autosave"): the state is copied between two frames into a buffer kept
// for the run, and checksummed and written by another thread.
#pragma once
#include <chrono>
#include <cstdio>
#include <future>
#include <string>
#include <vector>

#include "ctr/autosave.h"
#include "ctr/runtime/runtime.h"
#include "ctr/state.h"

namespace personarm::ctr {

struct Autosaver {
    AutosaveTrigger trigger;
    std::string path;  // <save dir>/states/autosave.state
    std::vector<uint8_t> buf;
    std::future<void> write;  // after buf: its destructor waits for the write

    /// The buffer's pages taken before the game runs: growing it inside the first autosave cost about 70 ms more.
    void Reserve() { buf.resize(64u << 20), buf.clear(); }
    void Wait() {
        if (write.valid()) write.wait();
    }
    void Write(Runtime& rt) {
        const auto t0 = std::chrono::steady_clock::now();
        Wait();
        CaptureState(rt, buf);
        std::fprintf(stderr, "[autosave] frame %llu, %zu bytes, %.2f ms on the frame\n", static_cast<unsigned long long>(rt.frames), buf.size(),
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        write = std::async(std::launch::async, [this] {
            std::string err;
            SealState(buf);
            if (!WriteStateFile(buf, path, &err)) std::fprintf(stderr, "[autosave] %s\n", err.c_str());
        });
    }
};

} // namespace personarm::ctr
