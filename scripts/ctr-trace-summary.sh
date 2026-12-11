#!/usr/bin/env bash
# Sums up what a 3DS game asks of its runtime, from a run with RUST_LOG=zakuro_core=trace (docs/CTR_RUNTIME.md,
# "What SMT IV asks for"): the services it opens, the svcs it calls and the service commands it sends, with counts.
# The same summary of two runs (the reference runtime and ours) is what milestones 1-5 diff.
#
#   RUST_LOG=zakuro_core=trace <runtime> <image> --mute --headless 600 > trace.log 2>&1
#   scripts/ctr-trace-summary.sh trace.log
set -euo pipefail
log=${1:?usage: ctr-trace-summary.sh <trace log>}
echo "services opened:"
grep -aoE 'GetServiceHandle\("[^"]+"\)' "$log" | sort | uniq -c | sort -rn
echo "svcs:"
grep -aoE '\] svc 0x[0-9A-F]{2}' "$log" | awk '{print $3}' | sort | uniq -c | sort -rn
echo "service commands:"
grep -aoE 'IPC [^ ]+ cmd 0x[0-9A-F]{4}' "$log" | sort | uniq -c | sort -rn
