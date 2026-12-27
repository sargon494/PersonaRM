#!/usr/bin/env bash
# Wraps the Linux release archive in an AppImage: PersonaRM-<tag>-x86_64.AppImage + .sha256. The archive's
# flat folder goes to usr/lib/personarm/ unchanged, so the launcher still finds personarm_* and data/ next
# to itself, and the binaries still load libSDL3.so.0 / libtcc.so through $ORIGIN. User data stays in the
# usual XDG folders (~/.local/share/PersonaRM): the AppImage itself is read-only. Used by release.yml.
#
#   scripts/package-appimage.sh <tag> <linux tar.gz> [out dir]
#   APPIMAGETOOL: appimagetool to use (default: downloaded, pinned, into the out dir)
set -euo pipefail
[ $# -ge 2 ] || { echo "usage: $0 <tag> <linux tar.gz> [out]" >&2; exit 2; }
tag=$1 archive=$2 out=${3:-dist}
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
tools=$out/appimage-tools
mkdir -p "$tools"

# Pinned tool and runtime, checked by SHA-256 (appimagetool would otherwise fetch the latest runtime).
fetch() {  # url sha256 dest
    [ -f "$3" ] && echo "$2  $3" | sha256sum -c --quiet - 2>/dev/null && return 0
    curl -fsSL --retry 3 -o "$3" "$1"
    echo "$2  $3" | sha256sum -c --quiet -
}
tool=${APPIMAGETOOL:-}
if [ -z "$tool" ]; then
    tool=$tools/appimagetool-x86_64.AppImage
    fetch https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage \
        ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0 "$tool"
    chmod +x "$tool"
fi
runtime=$tools/runtime-x86_64
fetch https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64 \
    2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d "$runtime"

app=$out/appdir  # not PersonaRM-*: release.yml uploads dist/PersonaRM-*
rm -rf "$app"
mkdir -p "$app/usr/lib/personarm"
tar -xzf "$archive" -C "$app/usr/lib/personarm"
[ -x "$app/usr/lib/personarm/PersonaRM" ] || { echo "no PersonaRM launcher in $archive" >&2; exit 1; }
install -m 644 "$root/packaging/linux/personarm.desktop" "$app/personarm.desktop"
install -m 644 "$root/site/assets/logo-480.png" "$app/personarm.png"
ln -s personarm.png "$app/.DirIcon"
cat > "$app/AppRun" <<'RUN'
#!/bin/sh
# The launcher finds personarm_sdl, personarm_native, personarm_ctr and data/ next to itself.
here=$(dirname "$(readlink -f "$0")")
exec "$here/usr/lib/personarm/PersonaRM" "$@"
RUN
chmod 755 "$app/AppRun"

name=PersonaRM-$tag-x86_64.AppImage
rm -f "$out/$name"
# APPIMAGE_EXTRACT_AND_RUN: the build machine may have no FUSE.
APPIMAGE_EXTRACT_AND_RUN=1 ARCH=x86_64 "$tool" --no-appstream --runtime-file "$runtime" "$app" "$out/$name"
rm -rf "$app" "$tools"
# Extract it again and check it holds the archive's program files and nothing else.
check=$(cd "$out" && pwd)/appimage-check
rm -rf "$check" && mkdir -p "$check"
(cd "$check" && "../$name" --appimage-extract >/dev/null)
"$here/check-release-files.sh" --dir "$check/squashfs-root/usr/lib/personarm"
rm -rf "$check"
(cd "$out" && sha256sum "$name" > "$name.sha256")
cat "$out/$name.sha256"
