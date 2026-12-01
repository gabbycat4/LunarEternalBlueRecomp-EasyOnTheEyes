#!/usr/bin/env bash
# Apply LunarRecomp's engine patches in external/segacdrecomp's working tree (never committed
# there). Safe to run again: an already applied patch is skipped.
#   segacdrecomp-savestate.patch  needed by the game (save states: CD audio pipeline snapshot)
#   segacdrecomp-probe.patch      needed only by tools/lunar_generate.py capture
set -euo pipefail
cd "$(dirname "$0")/.."
ENGINE=external/segacdrecomp
for p in savestate probe; do
    f="$PWD/patches/segacdrecomp-$p.patch"
    if git -C "$ENGINE" apply --reverse --check "$f" 2>/dev/null; then echo "  $p: already applied"
    else git -C "$ENGINE" apply "$f" && echo "  $p: applied"; fi
done
