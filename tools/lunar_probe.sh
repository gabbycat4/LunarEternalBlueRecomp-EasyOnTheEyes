#!/usr/bin/env bash
# Lunar first boot through the engine's diagnostic probe (original code, interpreted).
# Builds segacd_module_recompiler + segacd_bios_floor_probe once, then runs the probe.
# usage (from ~/Projects/LunarEternalBlueRecomp):  bash tools/lunar_probe.sh [RUN_NAME] [START_PRESS_FRAMES]
#   RUN_NAME            output folder under work/probe/ (default: boot1)
#   START_PRESS_FRAMES  comma list of frames to press Start for 10 frames, e.g. "1500,1800"
# Env overrides: DEADLINE (sub-CPU clocks, ~208k per frame), SNAPS (comma frame list),
#   BRAM (8 KB backup RAM image to start from, e.g. work/bram/blank.brm = BIOS-formatted empty).
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT=$PWD
ENGINE=${ENGINE:-$ROOT/external/segacdrecomp}
BIOS="$ROOT/Sega CD (U) - Model 1 v1.10 (1992).bin"
DISC="$ROOT/work/lunar.sgcd"
TOOLS="$ROOT/build/tools"
RUN=${1:-boot1}
OUT="$ROOT/work/probe/$RUN"

[ -f "$ENGINE/runner/cd/machine.h" ] || { echo "engine not found at $ENGINE"; exit 1; }
[ -f "$DISC" ] || { echo "missing $DISC (run tools/segacd/disc_image.py first)"; exit 1; }
[ -d "$OUT" ] && { echo "$OUT already exists; pick another run name"; exit 1; }

gen=(); command -v ninja >/dev/null && gen=(-G Ninja)
[ -f "$TOOLS/CMakeCache.txt" ] || cmake -S "$ENGINE" -B "$TOOLS" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF "${gen[@]}"
cmake --build "$TOOLS" --config Release --parallel "$(nproc)" \
        --target segacd_module_recompiler segacd_bios_floor_probe >/dev/null
PROBE=$(find "$TOOLS" -type f -name segacd_bios_floor_probe -perm -u+x | head -1)
[ -n "$PROBE" ] || { echo "probe not built"; exit 1; }

# Snapshot (screenshot + RAM) every 60 frames up to 3000 (max 64 frames).
SNAPS=${SNAPS:-$(seq -s, 60 60 3000)}
export SEGACD_PROBE_SNAPSHOT_FRAMES="$SNAPS"
export SEGACD_PROBE_VECTOR_CHANGES=1
if [ -n "${BRAM:-}" ]; then
  [ -f "$BRAM" ] && [ "$(stat -c %s "$BRAM")" = 8192 ] || { echo "BRAM must be an 8192-byte file: $BRAM"; exit 1; }
  export SEGACD_PROBE_BRAM_IMAGE="$(realpath "$BRAM")"
fi
if [ -n "${2:-}" ]; then
  ev=""; for f in ${2//,/ }; do ev+="${ev:+,}$f:10:0x80"; done   # 0x80 = Start
  export SEGACD_PROBE_PAD_EVENTS="$ev" SEGACD_PROBE_PAD_EVENTS_OVERRIDE_START=1
fi
export SDL_AUDIODRIVER=dummy
export SEGACD_PROBE_MAX_STEPS=${MAX_STEPS:-20000000000}   # needs patches/segacdrecomp-probe.patch
mkdir -p "$OUT"
DEADLINE=${DEADLINE:-650000000}
echo "probe: $PROBE"; echo "run: $OUT  deadline: $DEADLINE  pads: ${SEGACD_PROBE_PAD_EVENTS:-none}  bram: ${SEGACD_PROBE_BRAM_IMAGE:-probe default}"
start=$(date +%s)
"$PROBE" "$BIOS" "$DEADLINE" "$OUT" "$DISC" > "$OUT/probe.log" 2>&1 || echo "probe exit code $?"
echo "done in $(( $(date +%s) - start )) s; log lines: $(wc -l < "$OUT/probe.log")"
tail -25 "$OUT/probe.log"
ls "$OUT" | grep -c ppm | xargs echo "screenshots:"
du -sh "$OUT"
