#pragma once

// The ARM11 interpreter of docs/CTR_RUNTIME.md (milestone 2): ARMv6K ARM and Thumb with VFPv2, run one instruction
// at a time on the same Context and page tables as the recompiled code, for the code the library has no entry for
// and the instructions it hands to Host::interpret. The run loop (kernel.cpp) goes back to the recompiled code as
// soon as r15 reaches an address the library knows.

#include <string>

#include "ctr/runtime/abi.h"

namespace personarm::ctr {

/// Runs the instruction at ctx->r[15] (Thumb when ctx->thumb) and leaves r15 at the next one. An svc sets
/// ctx->exit = EXIT_SVC and ctx->svc, r15 after it, as recompiled code does. Accesses through the page tables, or
/// the host callbacks where a page has no pointer. False for anything it does not run (undefined, bkpt, a fetch
/// from an unmapped page), with a message naming the address and opcode; r15 is left on the instruction.
bool InterpretOne(Context* ctx, std::string* err);

} // namespace personarm::ctr
