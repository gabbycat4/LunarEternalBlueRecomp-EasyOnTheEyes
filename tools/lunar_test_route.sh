# Shared by the save-state tests (source it): Lunar's own save and scripted buttons, no window.
# Frames: 2100 title, 2400 file menu, 4250-4600 loading the area, 4700 field (Salyan desert),
# walking from 5000, a random battle from about 5400.
SAVE="$ROOT/work/bram/1207-0254.brm"
[ -f "$SAVE" ] || { echo "missing $SAVE (in-game save, slot 1 in the Salyan desert)"; exit 1; }
PADS=(); for f in 700 1000 1300 1600 1900 2200 2500 2800 3100 3400; do PADS+=("$f:8:0x80"); done
for f in 3700 4000 4300; do PADS+=("$f:8:0x20"); done
PADS+=(5000:200:0x08 5300:200:0x04)
args=(); for p in "${PADS[@]}"; do args+=(--pad "$p"); done
