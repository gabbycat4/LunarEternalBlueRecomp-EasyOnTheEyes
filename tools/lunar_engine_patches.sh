#!/usr/bin/env bash
# Apply LunarRecomp's engine patches in external/segacdrecomp's working tree (never committed
# there). Safe to run again: an already applied patch is skipped.
#   segacdrecomp-savestate.patch  needed by the game (save states: CD audio pipeline snapshot)
#   segacdrecomp-wordram2m.patch  needed by the game AND the probe: Main CPU access to 2M Word RAM
#                                 it doesn't own is dropped (hardware), not stalled (notes.txt)
#   segacdrecomp-probe.patch      needed only by tools/lunar_generate.py capture
set -euo pipefail
cd "$(dirname "$0")/.."
ENGINE=external/segacdrecomp
for p in savestate wordram2m probe; do
    f="$PWD/patches/segacdrecomp-$p.patch"
    if git -C "$ENGINE" apply --reverse --check "$f" 2>/dev/null; then echo "  $p: already applied"
    else git -C "$ENGINE" apply "$f" && echo "  $p: applied"; fi
done
