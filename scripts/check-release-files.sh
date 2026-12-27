#!/usr/bin/env bash
# Linux counterpart of check-release-files.ps1: fails unless a release folder (or .tar.gz) holds
# exactly the expected program files: never recompiled game code (modules.so, smt4.so, generated .c,
# manifest.json from a native cache), game data or BIOS; the only Rust programs are the prebuilt 3DS
# ones, 3dsrecomp and smt4, and no Rust project ships. For a folder it also checks that the
# programs find their libraries next to themselves (RUNPATH $ORIGIN).
#
#   scripts/check-release-files.sh --dir <folder> | --archive <file.tar.gz>
set -euo pipefail
expected='3dsrecomp
LICENSE
PersonaRM
README.md
THIRD_PARTY_NOTICES.md
data/achievements/p2ep.json
data/achievements/p2is.json
data/achievements/smt4.json
data/achievements/smt4a.json
docs/LAUNCHER.md
docs/NATIVE_CODE.md
docs/SETTINGS.md
games/smt4/overrides/multipliers.c
games/smt4/overrides/recruit.c
games/smt4/overrides/widescreen.c
libSDL3.so.0
libtcc.so
licenses/Kenney-Input-Prompts-License.txt
licenses/Rust-crates.txt
licenses/TinyCC-LICENSE.txt
licenses/TinyCC-SOURCE.txt
personarm_ctr
personarm_native
personarm_sdl
smt4'
case "${1:-}" in
    --dir) files=$(cd "$2" && find . -type f -o -type l | sed 's|^\./||' | LC_ALL=C sort) ;;
    --archive) files=$(tar -tzf "$2" | sed 's|^\./||' | grep -v '/$' | grep . | LC_ALL=C sort) ;;
    *) echo "usage: $0 --dir <folder> | --archive <file.tar.gz>" >&2; exit 2 ;;
esac
# Named first, so the message says why: a prepared 3DS folder (recompiled code, build output) or a game image.
# The only .c files allowed are the listed hand-written enhancements of games/smt4/overrides, the only
# libraries libSDL3.so.0 and libtcc.so.
bad=$(echo "$files" | grep -E '(^|/)(code|port|target|3dsrecomp|native|c|src)/|\.(3ds|cci|cxi|a|lib|o|c|h|dll|so|hints|key|rs|toml|lock)$|librecomp' | grep -vxF "$expected" || true)
if [ -n "$bad" ]; then
    echo "recompiled code, build output or game data must never ship:" >&2
    echo "$bad" >&2
    exit 1
fi
if [ "$files" != "$expected" ]; then
    echo "release files differ from the allowed list (no generated game code may ship):" >&2
    diff <(echo "$expected") <(echo "$files") >&2 || true
    exit 1
fi
if [ "$1" = --dir ]; then
    for f in personarm_sdl personarm_native; do
        readelf -d "$2/$f" | grep -q 'R.*PATH.*\$ORIGIN' || { echo "$f: no RUNPATH \$ORIGIN (would not find its libraries)" >&2; exit 1; }
    done
fi
echo "release files OK ($(echo "$files" | wc -l) files, no generated game code)"
