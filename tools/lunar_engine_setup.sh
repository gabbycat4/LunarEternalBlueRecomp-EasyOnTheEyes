#!/usr/bin/env bash
# One-time setup: make the Sega CD engine and the Z80 front end git submodules of LunarRecomp.
#   external/segacdrecomp  = github.com/mstan/segacdrecomp  @ 73c9508 (+ its initialised submodules)
#   external/z80-frontend  = github.com/mstan/smsggrecomp   @ 7d644bc
# Everything is cloned from the local SonicCDRecomp copy (no download, hard-linked objects, same
# commits); the remotes then point at GitHub, so a fresh clone of LunarRecomp gets them from there
# (git clone --recursive). Finally the engine patches (patches/, see tools/lunar_engine_patches.sh)
# are applied in the engine's working tree, not committed there.
set -euo pipefail
cd "$(dirname "$0")/.."
SRC=${SRC:-SonicCDRecomp/external}

clone_tree() {   # clone_tree SOURCE_REPO DEST: same commit, GitHub remote, initialised submodules only
    local src=$1 dst=$2 commit url
    commit=$(git -C "$src" rev-parse HEAD)
    url=$(git -C "$src" remote get-url origin)
    echo "  $dst <- $url @ ${commit:0:7}"
    git clone --quiet --no-checkout "$src" "$dst"
    git -C "$dst" remote set-url origin "$url"
    git -C "$dst" -c advice.detachedHead=false checkout --quiet "$commit"
    git -C "$src" submodule status | while read -r line; do
        case "$line" in -*) continue ;; esac               # not initialised in the source: skip
        local path
        path=$(echo "$line" | awk '{print $2}')
        git -C "$dst" submodule init -- "$path" >/dev/null
        rmdir "$dst/$path" 2>/dev/null || true
        clone_tree "$src/$path" "$dst/$path"
        git -C "$dst" submodule absorbgitdirs -- "$path" >/dev/null
    done
}

[ -d "$SRC/segacdrecomp" ] || { echo "local engine copy not found at $SRC/segacdrecomp"; exit 1; }
[ ! -e external/segacdrecomp ] || { echo "external/segacdrecomp already exists"; exit 1; }
mkdir -p external
echo "Cloning from the local copy:"
clone_tree "$SRC/segacdrecomp" external/segacdrecomp
clone_tree "$SRC/z80-frontend" external/z80-frontend
echo "Registering submodules:"
git submodule add https://github.com/mstan/segacdrecomp.git external/segacdrecomp
git submodule add https://github.com/mstan/smsggrecomp.git external/z80-frontend
git submodule absorbgitdirs
bash tools/lunar_engine_patches.sh
echo "Done. Submodules:"
git submodule status --recursive | grep -v '^-'
