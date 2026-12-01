#!/usr/bin/env bash
# Save-state self-test (Step 1): save -> run -> load -> replay -> compare every frame.
# usage (from ~/Projects/LunarRecomp):  bash tools/lunar_state_test.sh [POINTS]
#   POINTS = X:span,... (default: the points below). Uses the worldmap scenario's
#   save (copied) and scripted pads, headless and muted.
# Output: work/measure/statetest.run.txt; [LUNAR-STATE] lines are printed.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT=$PWD
EXE="$ROOT/build/native/runtime/LunarRecomp"
BIOS="$ROOT/Sega CD (U) - Model 1 v1.10 (1992).bin"
DISC="$ROOT/work/lunar.sgcd"
OUT="$ROOT/work/measure"; mkdir -p "$OUT"
[ -x "$EXE" ] || { echo "build first: python3 tools/lunar_generate.py build"; exit 1; }
#  200:120   BIOS screen / boot
#  1500:600  opening part (logo / movie: CD streaming, Word RAM swaps)
#  8100:250  title -> file menu
#  8420:500  Continue: loading the save and the area from disc
#  9300:300  world map, walking
#  9700:400  random battle starts (~9720) and runs
POINTS=${1:-200:120,1500:600,8100:250,8420:500,9300:300,9700:400}
LAST=$(echo "$POINTS" | tr ',' '\n' | awk -F: '{e=$1+$2; if(e>m)m=e} END{print m}')
FRAMES=$((LAST + 10))
PADS=(8160:10:0x80 8300:6:0x02 8400:10:0x80            # title -> file menu -> 1:LORATH
      9300:180:0x08 9500:180:0x02 9700:180:0x04 9900:180:0x01   # walk right, down, left, up
      10200:360:0x08 10600:360:0x02)
cp "$ROOT/work/bram/jgenesis-lorath.bram" "$OUT/statetest.brm"
args=(); for p in "${PADS[@]}"; do args+=(--pad "$p"); done
set +e
LUNAR_STATE_SELFTEST="$POINTS" "$EXE" --bios "$BIOS" --disc "$DISC" --backup "$OUT/statetest.brm" \
    --headless --mute --frames "$FRAMES" "${args[@]}" > "$OUT/statetest.run.txt" 2>&1
code=$?
set -e
grep -E "LUNAR-STATE|Native execution stopped|Audio stopped" "$OUT/statetest.run.txt" || tail -20 "$OUT/statetest.run.txt"
echo "exit code $code (0 = all PASS, 5 = a difference, other = stopped)"
