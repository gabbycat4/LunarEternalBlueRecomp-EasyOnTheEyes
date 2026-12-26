#!/usr/bin/env bash
# Undo test: save, play on, load, undo, undo again; also an empty undo and a damaged state
# (both must change nothing). Every step is compared byte for byte; in-game saves must not move.
# usage:  bash tools/lunar_state_undo_test.sh [POINTS]      POINTS = X:span,...
# Uses its own folder (work/measure/undo); your real slots are not touched.
set -uo pipefail
cd "$(dirname "$0")/.."
ROOT=$PWD
EXE=${EXE:-$ROOT/build/native/runtime/LunarRecomp}
BIOS="$ROOT/Sega CD (U) - Model 1 v1.10 (1992).bin"
DISC="$ROOT/work/lunar.sgcd"
DIR=${DIR:-$ROOT/work/measure/undo}
source tools/lunar_test_route.sh
#  1500:300 opening   4350:450 loading -> field   5100:500 walking -> battle
POINTS=${1:-1500:300,4350:450,5100:500}
fails=0
for pt in ${POINTS//,/ }; do
    X=${pt%%:*}; SPAN=${pt##*:}
    D="$DIR/$(date +%Y%m%d-%H%M%S)-$X"; mkdir -p "$D"; cp "$SAVE" "$D/lunar.brm"
    LUNAR_STATE_UNDO_TEST="$X:$SPAN:3" "$EXE" --bios "$BIOS" --disc "$DISC" --backup "$D/lunar.brm" \
        --headless --mute --frames $((X + SPAN + 10)) "${args[@]}" > "$D/log.txt" 2>&1 || fails=$((fails + 1))
    grep -E "LUNAR-SLOTS|Native execution stopped" "$D/log.txt"
done
[ $fails = 0 ] && echo "undo test: all PASS" || echo "undo test: $fails point(s) FAILED"
