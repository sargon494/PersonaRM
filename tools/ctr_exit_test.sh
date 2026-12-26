#!/usr/bin/env bash
# ctr_exit_test.sh <personarm_ctr> <image.3ds> <native library> <scratch dir>
# Leaves a Native run every way a player can, with sound on and the GPU renderer, and checks each exit code: Back to
# the launcher (0), Quit with PRM_LAUNCHER set (3), Quit without it (0), the end of --frames (0). The window is hidden
# and SDL's dummy audio driver plays nothing. Build personarm_ctr in Debug (the debug CRT) or with ASan so a double
# free stops the run instead of passing. Needs the game image, so not in CI: tests/unit/test_ctr_teardown.cpp checks
# the same teardown on SDL's dummy drivers without one.
set -u
exe=$1 image=$2 native=$3 scratch=$4
mkdir -p "$scratch"
export SDL_AUDIO_DRIVER=dummy
fails=0
# case <name> <expected exit> <menu moves, "" = no menu> <launcher 0|1> <frames>
case_() {
    local name=$1 want=$2 nav=$3 launcher=$4 frames=$5 dir=$scratch/$1
    rm -rf "$dir"; mkdir -p "$dir/save"
    (
        [ -n "$nav" ] && export PRM_MENU_AT=120 PRM_MENU_NAV=$nav
        [ "$launcher" = 1 ] && export PRM_LAUNCHER=1
        "$exe" run "$image" --native "$native" --hidden --renderer gpu --resolution 2 --fixed-clock --frames "$frames" \
            --save-dir "$dir/save" >"$dir/stdout.txt" 2>"$dir/stderr.txt"
    )
    local got=$? ran
    ran=$(sed -n 's/^\([0-9]*\) frames,.*/\1/p' "$dir/stdout.txt")
    # a menu exit stops the run before --frames; the end of the run reaches it
    local stopped=0
    [ -n "$ran" ] && { [ -z "$nav" ] && [ "$ran" = "$frames" ]; } && stopped=1
    [ -n "$ran" ] && { [ -n "$nav" ] && [ "$ran" -lt "$frames" ]; } && stopped=1
    if [ "$got" = "$want" ] && [ "$stopped" = 1 ]; then
        echo "ok   $name: exit $got after $ran frames"
    else
        echo "FAIL $name: exit $got (want $want) after ${ran:-?} frames; $dir/stderr.txt"
        fails=$((fails + 1))
    fi
}
case_ back     0 .dddo  1 3000   # Resume, Fullscreen, Settings, Back to the launcher
case_ quit-all 3 .ddddo 1 3000   # ... Quit: the launcher stays closed
case_ quit     0 .dddo  0 3000   # no launcher: no Back item, Quit is the fourth
case_ end      0 ""     0 400
[ "$fails" = 0 ] && echo "all exits clean" || echo "$fails failed"
exit "$fails"
