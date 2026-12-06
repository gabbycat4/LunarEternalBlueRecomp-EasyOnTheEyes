#!/usr/bin/env bash
# Builds "Lunar: Eternal Blue - Easy on the Eyes" as an AppImage on this PC.
#
#   bash tools/release/make_appimage.sh
#
# Writes LunarEternalBlue-EasyOnTheEyes-<version>-x86_64.AppImage in the repository folder.
# Needs: the native build (python3 tools/lunar_generate.py build), curl, strip.
#
# Release rules (SonicCDRecomp/segacdrecomp RELEASING.md): only the native game goes in.
# Never the BIOS, the disc or a converted image, extracted programs, generated catalogs,
# dumps, logs or saves (checked below; the one allowed .brm is the empty BIOS-formatted
# seed, checked by its SHA-256). The license texts and third-party notices go in.
# SDL2 is NOT bundled (every desktop distribution has it); the program is built against
# this system's C library, so it runs on distributions as new as this one. The launcher
# needs python3 and Zenity or KDialog on the player's system.
set -euo pipefail
cd "$(dirname "$0")/../.."
ROOT=$PWD
VERSION=$(python3 -c "import re;print(re.search(r'\"version\": \"([^\"]+)\"',open('launcher/launcher.py').read())[1])")
ENGINE=external/segacdrecomp
GENESIS=$ENGINE/external/segagenesisrecomp
EXE=build/native/runtime/LunarRecomp
OUT="LunarEternalBlue-EasyOnTheEyes-$VERSION-x86_64.AppImage"
APP=build/release/AppDir
BIOS="Sega CD (U) - Model 1 v1.10 (1992).bin"

[ -x "$EXE" ] || { echo "Build first: python3 tools/lunar_generate.py build" >&2; exit 1; }
[ ! -e "$OUT" ] || { echo "$OUT already exists; move it away first." >&2; exit 1; }
git diff --quiet -- game launcher packaging tools CMakeLists.txt ||
    echo "Note: uncommitted changes in game/launcher/packaging/tools - the package records the dirty revision."

rm -rf "$APP"
mkdir -p "$APP/usr/bin/tools/segacd" "$APP/usr/bin/seed" "$APP/usr/share/doc/lunar/licenses"
cp "$EXE" "$APP/usr/bin/LunarRecomp"
strip --strip-unneeded "$APP/usr/bin/LunarRecomp"
cp launcher/launcher.py "$APP/usr/bin/launcher.py"
cp "$ENGINE/tools/segacd/disc_image.py" "$APP/usr/bin/tools/segacd/disc_image.py"
python3 tools/segacd_blank_bram.py "$APP/usr/bin/seed/blank.brm"
cp launcher/AppRun "$APP/AppRun"
cp packaging/linux/lunar.desktop packaging/linux/lunar.svg "$APP/"
ln -s lunar.svg "$APP/.DirIcon"
cp README.md LICENSE "$APP/usr/share/doc/lunar/"
L="$APP/usr/share/doc/lunar/licenses"
cp "$ENGINE/LICENSE.md"                    "$L/segacdrecomp-LICENSE.md"
cp "$ENGINE/LICENSE-recompiler"            "$L/segacdrecomp-LICENSE-recompiler.txt"
cp "$ENGINE/runner/cd/ARES-LICENSE.txt"    "$L/ares-LICENSE.txt"
cp "$GENESIS/LICENSE.md"                   "$L/segagenesisrecomp-LICENSE.md"
cp "$GENESIS/LICENSE-recompiler"           "$L/segagenesisrecomp-LICENSE-recompiler.txt"
cp "$GENESIS/THIRD-PARTY-LICENSES.md"      "$L/segagenesisrecomp-THIRD-PARTY-LICENSES.md"
cp build/native/_deps/segacd_recomp_ui_source-src/LICENSE "$L/recomp-ui-LICENSE.txt"
cp build/native/_deps/recomp_image_chdr-src/LICENSE.txt   "$L/libchdr-LICENSE.txt"
{
    echo "Lunar: Eternal Blue - Easy on the Eyes $VERSION"
    echo "source: $(git rev-parse HEAD)$(git diff --quiet || echo ' (dirty)')"
    echo "engine: $(git -C "$ENGINE" rev-parse HEAD)"
    echo "built:  $(date -u +%Y-%m-%dT%H:%M:%SZ) on $(uname -sm)"
} > "$APP/usr/share/doc/lunar/BUILD-INFO.txt"

# Nothing from the game, no saves (except the checked empty seed), no logs or dumps.
bad=$(find "$APP" -type f \( -iname '*.bin' -o -iname '*.cue' -o -iname '*.iso' -o -iname '*.sgcd' \
      -o -iname '*.tsk' -o -iname '*.sav' -o -iname '*.ramc' -o -iname '*.log' -o -iname '*.mot' \
      -o -iname '*.ram' -o -iname '*.ppm' -o -iname 'lunar-settings.ini' -o -iname '*.brm' \) \
      ! -path "$APP/usr/bin/seed/blank.brm")
if [ -n "$bad" ]; then echo "Refusing: these must not be in the package:" >&2; echo "$bad" >&2; exit 1; fi
[ "$(sha256sum "$APP/usr/bin/seed/blank.brm" | cut -d' ' -f1)" = \
  4390aad972163d9bbc8a8cd7d32e86b216e5a17a0d795c7d230942155e6a895b ] || { echo "Seed is not the empty BRAM." >&2; exit 1; }
if [ -f "$BIOS" ]; then
    copy=$(find "$APP" -type f -size "$(stat -c %s "$BIOS")c" -exec cmp -s {} "$BIOS" \; -print)
    [ -z "$copy" ] || { echo "The BIOS is in the package ($copy); stopping." >&2; exit 1; }
fi
big=$(find "$APP" -type f -size +100M ! -path "$APP/usr/bin/LunarRecomp")
[ -z "$big" ] || { echo "Unexpected large files: $big" >&2; exit 1; }

chmod -R u+rwX,go+rX,go-w "$APP"
chmod 755 "$APP/AppRun" "$APP/usr/bin/LunarRecomp" "$APP/usr/bin/launcher.py"

# Pinned, checksum-verified appimagetool + runtime (shared Genesis helper).
source "$GENESIS/tools/release/appimage.sh"
genesis_appimage_tools "$ROOT/build/release"
genesis_package_appimage "$APP" "$OUT"
sha256sum "$OUT" | tee "$OUT.sha256"
echo
echo "Built $OUT"
echo "Contents:"; (cd "$APP" && find . \( -type f -o -type l \) | sort | sed 's/^/  /')
