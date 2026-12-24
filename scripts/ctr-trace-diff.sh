#!/usr/bin/env bash
# Where two 3DS runs part ways (docs/CTR_RUNTIME.md, "How far it gets"): the reference runtime's trace
# (RUST_LOG=zakuro_core=trace) against ours (personarm_ctr run --trace). Each thread's calls are compared on
# their own, since the two schedulers may interleave threads differently: the svc and where it was called from,
# and the service commands it sent (registers are left out; ticks and addresses differ between runs).
#
#   scripts/ctr-trace-diff.sh reference.log ours.log
set -euo pipefail
ref=${1:?usage: ctr-trace-diff.sh <reference trace> <our trace>}
ours=${2:?usage: ctr-trace-diff.sh <reference trace> <our trace>}

# one line per call, "<thread> <call>": svc lines as "svc 0xNN @0xPC", IPC lines under the thread of the svc
# before them
calls() {
    sed -E 's/^\[[0-9TZ:.-]+ +[A-Z]+ +[^]]+\] //' "$1" | awk '
        /^\[[^]]+\] svc 0x/ { t = substr($1, 2, length($1) - 2); print t, $2, $3, $8; next }
        /^IPC / && t != "" { print t, $2, $3, $4 }'
}

{ calls "$ref" | sed 's/^/R /'; calls "$ours" | sed 's/^/O /'; } | awk '
    { side = $1; t = $2; call = $3 " " $4 " " $5; i = ++n[side, t]; c[side, t, i] = call; threads[t] = 1 }
    END {
        for (t in threads) {
            r = n["R", t] + 0; o = n["O", t] + 0; first = 0
            for (i = 1; i <= r && i <= o; i++) if (c["R", t, i] != c["O", t, i]) { first = i; break }
            if (first) printf "%s: call %d differs: reference \"%s\", ours \"%s\" (%d and %d calls)\n", t, first, c["R", t, first], c["O", t, first], r, o
            else if (o < r) printf "%s: the first %d calls match, the reference goes on to %d; next there: \"%s\"\n", t, o, r, c["R", t, o + 1]
            else printf "%s: all %d calls of the reference match (ours made %d)\n", t, r, o
        }
    }' | sort
