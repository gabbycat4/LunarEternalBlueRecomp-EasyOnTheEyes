#!/usr/bin/env bash
# Phase 4 measurements: run the native build headless with a scripted pad and a motion log,
# then summarise it.  usage (from ~/Projects/LunarRecomp):  bash tools/lunar_measure.sh SCENARIO
#   worldmap  jgenesis save -> Continue LORATH -> walk R/D/L/U 3 s each on the world map
# Output: work/measure/<scenario>.mot (log), .csv (per frame), .txt (summary)
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT=$PWD
EXE="$ROOT/build/native/runtime/LunarRecomp"
BIOS="$ROOT/Sega CD (U) - Model 1 v1.10 (1992).bin"
DISC="$ROOT/work/lunar.sgcd"
SCEN=${1:-worldmap}
OUT="$ROOT/work/measure"; mkdir -p "$OUT"
[ -x "$EXE" ] || { echo "build first: python3 tools/lunar_generate.py build"; exit 1; }

case "$SCEN" in
  worldmap)
    SAVE="$ROOT/work/bram/jgenesis-lorath.bram"; FRAMES=11000
    PADS=(8160:10:0x80 8300:6:0x02 8400:10:0x80            # title -> file menu -> 1:LORATH
          9300:180:0x08 9500:180:0x02 9700:180:0x04 9900:180:0x01   # walk right, down, left, up
          10200:360:0x08 10600:360:0x02) ;;                 # longer walks
  dash)   # calmer-dash measurement: walk, then dash (A = PS Square) on the world map, RAM per frame
    SAVE="$ROOT/work/bram/jgenesis-lorath.bram"; FRAMES=9900; RAM=1; FROM=8900
    PADS=(8160:10:0x80 8300:6:0x02 8400:10:0x80            # title -> file menu -> 1:LORATH
          9000:120:0x08 9200:120:0x48                       # walk right 2 s, dash right 2 s
          9400:120:0x02 9600:120:0x42) ;;                   # walk down 2 s, dash down 2 s
  *) echo "unknown scenario $SCEN"; exit 1 ;;
esac

RAM=${RAM:-0}; FROM=${FROM:-0}
cp "$SAVE" "$OUT/$SCEN.brm"            # the game may write to it; the original stays untouched
args=(); for p in "${PADS[@]}"; do args+=(--pad "$p"); done
rm -f "$OUT/$SCEN".mot-*.ppm
mkdir -p "$OUT/$SCEN.video-dump"; rm -f "$OUT/$SCEN.video-dump"/*.ppm
LUNAR_MOTION_FROM=$FROM LUNAR_VIDEO_DUMP="$OUT/$SCEN.video-dump" LUNAR_VIDEO_CHECK="$OUT/$SCEN.video.csv" LUNAR_MOTION_SNAP_EVERY=${SNAP_EVERY:-60} "$EXE" --bios "$BIOS" --disc "$DISC" --backup "$OUT/$SCEN.brm" \
       --headless --mute --frames "$FRAMES" --motion-log "$OUT/$SCEN.mot" $([ "$RAM" = 1 ] && echo --motion-ram) "${args[@]}" > "$OUT/$SCEN.run.txt" 2>&1 || true
echo "pictures every ${SNAP_EVERY:-60} frames: $OUT/$SCEN.mot-NNNNNN.ppm"
python3 "$ROOT/tools/lunar_motion.py" "$OUT/$SCEN.mot" --from 8400 --csv "$OUT/$SCEN.csv" | tee "$OUT/$SCEN.txt"
echo; echo "== run summary ($OUT/$SCEN.run.txt) =="
grep -E "LUNAR-VIDEO|Lunar frames|stopped" "$OUT/$SCEN.run.txt" || tail -5 "$OUT/$SCEN.run.txt"
