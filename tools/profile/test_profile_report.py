#!/usr/bin/env python3
"""Self-check of the bucket rules: python tools/profile/test_profile_report.py"""
import os
import sys

sys.path.insert(0, os.path.dirname(__file__))
from profile_report import bucket_of, lib_of  # noqa: E402

# Innermost non-neutral frame decides; C runtime and std:: glue are skipped.
assert bucket_of(["x ucrtbase.dll", "h personarm::Ps1Gpu::DrawTriangle", "g resident 80045B54"], "ep", []) == "GPU emulation"
assert bucket_of(["h std::_Func_impl_no_alloc<x>::_Do_call", "h personarm::hw::Mdec::Status"], "ep", []) == "MDEC emulation"
assert bucket_of(["g resident 80045B54", "h personarm::Engine::RunNative"], "ep", []) == "guest: PsyQ libetc"
assert bucket_of(["g ovl_F0042 800AD58C"], "ep", []) == "guest: game code"
assert bucket_of(["h personarm::Engine::TickTimers", "h personarm::Engine::SyncDevices"], "ep", []) == "timers/IRQ/SIO/bus"
assert bucket_of(["x d3d12.dll"], "ep", []) == "host (frame, present)"
# EP ranges apply to the EP resident EXE only; a libmap row wins for other games and modules.
assert lib_of("resident", 0x80045B54, "is", []) is None
assert lib_of("resident", 0x8003FF04, "is", [("resident", 0x8003FF04, 0x8003FF90, "libetc")]) == "libetc"
print("ok")
