#!/usr/bin/env bash
# Apply LunarRecomp's engine patches in external/segacdrecomp's working tree (never committed
# there). Safe to run again: an already applied patch is skipped.
#   segacdrecomp-savestate.patch  needed by the game (save states: CD audio pipeline snapshot)
#   segacdrecomp-wordram2m.patch  needed by the game AND the probe: Main CPU access to 2M Word RAM
#                                 it doesn't own is dropped (hardware), not stalled (notes.txt)
#   segacdrecomp-probe.patch      needed only by tools/lunar_generate.py capture
#   segacdrecomp-fastdisc.patch   F1 Fast disc loading: fast seek / 4x data reads (host settings, not saved)
#   segacdrecomp-subboost.patch   F1 Smooth busy areas: Sub CPU speed (host setting, not saved)
#   segacdrecomp-sectorguard.patch needed by the game: leftover music sectors never become file data (Dec 30)
#   z80-recomp-core-live-index.patch  needed by generate (Z80 driver self-patch at $0397)
set -euo pipefail
cd "$(dirname "$0")/.."
ENGINE=external/segacdrecomp
apply() {   # apply REPO PATCH NAME
    if git -C "$1" apply --reverse --check "$2" 2>/dev/null; then echo "  $3: already applied"
    else git -C "$1" apply "$2" && echo "  $3: applied"; fi
}
for p in savestate wordram2m probe fastdisc subboost sectorguard; do
    apply "$ENGINE" "$PWD/patches/segacdrecomp-$p.patch" "$p"
done
# z80-recomp-core-live-index.patch: Z80 generator reads LD IX/IY,(nn) operands live (Lunar's
# sound driver patches the operand at $0399); lives in the nested z80-recomp-core repo.
apply "$ENGINE/external/segagenesisrecomp/external/z80-recomp-core" "$PWD/patches/z80-recomp-core-live-index.patch" "z80 live-index"
# z80-frontend-live-groups.patch: SmsRecomp uses the live operand for every group of 2+ same-shape
# alternatives at a PC, even when other snapshots hold different code there (Lunar $0397).
apply "$PWD/external/z80-frontend" "$PWD/patches/z80-frontend-live-groups.patch" "z80 live-groups"
