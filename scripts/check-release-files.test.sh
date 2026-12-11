#!/usr/bin/env bash
# Test of check-release-files.sh (ctest unit_test_release_files): the exact list passes; game code, a game
# library, a Rust project or a missing prebuilt program fail. Synthetic empty files, no game data.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
list=$(sed -n "/^expected='/,/'$/p" "$here/check-release-files.sh" | sed "s/^expected='//; s/'$//")
make() {  # make <name> [extra file] [file to leave out]: an archive of the list
    rm -rf "$tmp/s" && mkdir -p "$tmp/s"
    for f in $list ${2:-}; do [ "$f" = "${3:-}" ] && continue; mkdir -p "$tmp/s/$(dirname "$f")"; : > "$tmp/s/$f"; done
    (cd "$tmp/s" && tar -czf "$tmp/$1.tar.gz" *)
}
check() { "$here/check-release-files.sh" --archive "$tmp/$1.tar.gz" > /dev/null 2>&1; }
make ok && check ok || { echo "the exact list was refused"; exit 1; }
for bad in native/smt4.so smt4.so c/code000.c games/smt4/Cargo.toml games/smt4/src/main.rs game.3ds smt4.hints; do
    make bad "$bad" && ! check bad || { echo "$bad was let through"; exit 1; }
done
make bad "" smt4 && ! check bad || { echo "a missing smt4 was let through"; exit 1; }
echo "release file rules OK"
