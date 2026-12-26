#!/usr/bin/env bash
# Save-state self-test (Step 1): save -> run -> load -> replay -> compare every frame.
# usage (from ~/Projects/LunarRecomp):  bash tools/lunar_state_test.sh [POINTS]
#   POINTS = X:span,... (default: the points below). Uses Lunar's own save (copied) and scripted pads, headless and muted.
# Output: work/measure/statetest.run.txt; [LUNAR-STATE] lines are printed.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT=$PWD
EXE=${EXE:-$ROOT/build/native/runtime/LunarRecomp}
BIOS="$ROOT/Sega CD (U) - Model 1 v1.10 (1992).bin"
DISC="$ROOT/work/lunar.sgcd"
OUT=${OUT:-$ROOT/work/measure}
source tools/lunar_test_route.sh
mkdir -p "$OUT"
[ -x "$EXE" ] || { echo "build first: python3 tools/lunar_generate.py build"; exit 1; }
#  200:120 BIOS screen   1500:300 opening movie   2150:150 title -> file menu   4350:450 loading -> field
#  5100:500 walking -> random battle
POINTS=${1:-200:120,1500:300,2150:150,4350:450,5100:500}
LAST=$(echo "$POINTS" | tr ',' '\n' | awk -F: '{e=$1+$2; if(e>m)m=e} END{print m}')
FRAMES=$((LAST + 10))
cp "$SAVE" "$OUT/statetest.brm"
set +e
LUNAR_STATE_SELFTEST="$POINTS" "$EXE" --bios "$BIOS" --disc "$DISC" --backup "$OUT/statetest.brm" \
    --headless --mute --frames "$FRAMES" "${args[@]}" > "$OUT/statetest.run.txt" 2>&1
code=$?
set -e
grep -E "LUNAR-STATE|Native execution stopped|Audio stopped" "$OUT/statetest.run.txt" || tail -20 "$OUT/statetest.run.txt"
echo "exit code $code (0 = all PASS, 5 = a difference, other = stopped)"
