#!/usr/bin/env bash
# Save-state restart test (Step 3): launch 1 saves a slot FILE at frame X and records the
# next span frames; launch 2 (a fresh process: every host pointer differs) loads that slot
# at its first frame, checks a capture equals the file, replays and compares every frame.
# usage:  bash tools/lunar_state_restart_test.sh [POINTS]
#   POINTS = X:span,... (default below). Lunar's own save (copied) + scripted pads, headless.
#   OLD_EXE=program  saves with that program and loads with this build (states across builds).
# Its own states folder: work/measure/restart/states (your real slots are not touched).
set -uo pipefail
cd "$(dirname "$0")/.."
ROOT=$PWD
EXE=${EXE:-$ROOT/build/native/runtime/LunarRecomp}
OLD_EXE=${OLD_EXE:-$EXE}
BIOS="$ROOT/Sega CD (U) - Model 1 v1.10 (1992).bin"
DISC="$ROOT/work/lunar.sgcd"
DIR=${DIR:-$ROOT/work/measure/restart}/$(date +%Y%m%d-%H%M%S)
source tools/lunar_test_route.sh
[ -x "$EXE" ] || { echo "build first: python3 tools/lunar_generate.py build"; exit 1; }
#  1500:300 opening movie (CD streaming)   4350:450 loading the area -> field   5100:500 walking -> battle
POINTS=${1:-1500:300,4350:450,5100:500}
mkdir -p "$DIR"
fails=0; slot=0
for pt in ${POINTS//,/ }; do
    X=${pt%%:*}; SPAN=${pt##*:}; slot=$((slot % 9 + 1)); FRAMES=$((X + SPAN + 10))
    for half in save load; do
        cp "$SAVE" "$DIR/lunar.brm"   # same backup RAM in both launches
        if [ $half = save ]; then T="save:$X:$SPAN:$slot:$DIR/rec-$X.bin"; RUN=$OLD_EXE; else RUN=$EXE; T="load:$slot:$DIR/rec-$X.bin"; fi
        LUNAR_STATE_RESTART_TEST="$T" "$RUN" --bios "$BIOS" --disc "$DISC" --backup "$DIR/lunar.brm" \
            --headless --mute --frames "$FRAMES" "${args[@]}" > "$DIR/$half-$X.txt" 2>&1
        code=$?
        grep -E "LUNAR-SLOTS|Native execution stopped|Audio stopped" "$DIR/$half-$X.txt"
        [ $code = 0 ] || { echo "  ($half at $X: exit code $code)"; fails=$((fails + 1)); break; }
    done
done
ls -l "$DIR/states" 2>/dev/null | tail -n +2
[ $fails = 0 ] && echo "restart test: all PASS" || echo "restart test: $fails point(s) FAILED"
