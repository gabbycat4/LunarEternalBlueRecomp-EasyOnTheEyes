#!/usr/bin/env bash
# Save-state restart test (Step 3): launch 1 saves a slot FILE at frame X and records the
# next span frames; launch 2 (a fresh process: every host pointer differs) loads that slot
# at its first frame, checks a capture equals the file, replays and compares every frame.
# usage (from ~/Projects/LunarRecomp):  bash tools/lunar_state_restart_test.sh [POINTS]
#   POINTS = X:span,... (default below). Worldmap save (copied) + scripted pads, headless.
# Its own states folder: work/measure/restart/states (your real slots are not touched).
set -uo pipefail
cd "$(dirname "$0")/.."
ROOT=$PWD
EXE="$ROOT/build/native/runtime/LunarRecomp"
BIOS="$ROOT/Sega CD (U) - Model 1 v1.10 (1992).bin"
DISC="$ROOT/work/lunar.sgcd"
DIR="$ROOT/work/measure/restart"
[ -x "$EXE" ] || { echo "build first: python3 tools/lunar_generate.py build"; exit 1; }
#  1500:600  opening movie (CD streaming); 8420:500 loading the save/area from disc;
#  9700:400  world map -> random battle
POINTS=${1:-1500:600,8420:500,9700:400}
PADS=(8160:10:0x80 8300:6:0x02 8400:10:0x80
      9300:180:0x08 9500:180:0x02 9700:180:0x04 9900:180:0x01
      10200:360:0x08 10600:360:0x02)
args=(); for p in "${PADS[@]}"; do args+=(--pad "$p"); done
rm -rf "$DIR"; mkdir -p "$DIR"
fails=0; slot=0
for pt in ${POINTS//,/ }; do
    X=${pt%%:*}; SPAN=${pt##*:}; slot=$((slot % 9 + 1)); FRAMES=$((X + SPAN + 10))
    for half in save load; do
        cp "$ROOT/work/bram/jgenesis-lorath.bram" "$DIR/lunar.brm"   # same backup RAM in both launches
        if [ $half = save ]; then T="save:$X:$SPAN:$slot:$DIR/rec-$X.bin"; else T="load:$slot:$DIR/rec-$X.bin"; fi
        LUNAR_STATE_RESTART_TEST="$T" "$EXE" --bios "$BIOS" --disc "$DISC" --backup "$DIR/lunar.brm" \
            --headless --mute --frames "$FRAMES" "${args[@]}" > "$DIR/$half-$X.txt" 2>&1
        code=$?
        grep -E "LUNAR-SLOTS|Native execution stopped|Audio stopped" "$DIR/$half-$X.txt"
        [ $code = 0 ] || { echo "  ($half at $X: exit code $code)"; fails=$((fails + 1)); break; }
    done
done
ls -l "$DIR/states" 2>/dev/null | tail -n +2
[ $fails = 0 ] && echo "restart test: all PASS" || echo "restart test: $fails point(s) FAILED"
