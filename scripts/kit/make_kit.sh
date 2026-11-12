#!/usr/bin/env bash
# Package the builder kit: what a player downloads to build the game from
# their own disc. It holds no game code and nothing made from it -- the
# translation and the compile happen on the player's machine
# (build-from-my-disc.sh).
#
#   scripts/kit/make_kit.sh <linux|windows|macos> <out dir> [--toolkit <patched ps3recomp>]
#
# Contents: this repository's files (what git tracks, or would, never what it
# ignores: the lift, the disc, builds and logs are all ignored), the toolkit
# already patched with Dear ImGui (so the player needs no git), and the
# platform's launchers at the top. Without --toolkit the toolkit is cloned at
# the pinned commit and patched here. Every file is put through
# scripts/check_clean.sh's rules before it is packed.
#
# Source, not binaries: the game's executable has to be compiled on the
# player's machine anyway (from their lift), and the toolkit compiled with the
# same compiler costs a few minutes there, against a prebuilt runtime whose
# C++ library, SDL2 and MinGW versions would have to match theirs.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
PLAT="${1:?linux|windows|macos}"; OUT="${2:?out dir}"; shift 2
TOOLKIT=""
while [ $# -gt 0 ]; do
    case "$1" in --toolkit) TOOLKIT="$(cd "${2:?}" && pwd)"; shift 2 ;; *) echo "unknown option $1" >&2; exit 2 ;; esac
done
case "$PLAT" in linux|windows|macos) ;; *) echo "platform: linux, windows or macos" >&2; exit 2 ;; esac
UPSTREAM=https://github.com/sp00nznet/ps3recomp.git
BASE=$(sed -n 's/^BASE=\([0-9a-f]*\).*/\1/p' "$ROOT/scripts/setup.sh")
IMGUI_TAG=$(sed -n 's/^IMGUI_TAG=\(.*\)/\1/p' "$ROOT/scripts/setup.sh")
ver=$(git -C "$ROOT" describe --tags --always --dirty 2>/dev/null || echo dev)
name="infamous2-kit-$PLAT-$ver"
mkdir -p "$OUT"; OUT="$(cd "$OUT" && pwd)"
stage="$OUT/$name"
rm -rf "$stage"; mkdir -p "$stage"

# ---- the repository's files -------------------------------------------------
list=$(git -C "$ROOT" ls-files -co --exclude-standard | grep -vE '^(\.github/|rpi/|docs/screenshots/)' | sort -u)
# Belt and braces over .gitignore: no path that is the game, the lift or a build.
if printf '%s\n' "$list" | grep -E '^(disc|work/src|work/out|work/runs|work/port/spu|work/port/build[^/]*|work/gamedata|work/PS3_GAME|gamedata|user|mods|hdd0)/|(^|/)EBOOT|\.(elf|self|psarc|bin|pkg|rap)$'; then
    echo "make_kit: the paths above must never be in a kit" >&2; exit 1
fi
printf '%s\n' "$list" | (cd "$ROOT" && scripts/check_clean.sh --list) >&2
printf '%s\n' "$list" | while IFS= read -r f; do
    [ -f "$ROOT/$f" ] || continue
    mkdir -p "$stage/$(dirname "$f")"
    cp -p "$ROOT/$f" "$stage/$f"
done

# ---- the toolkit, patched ---------------------------------------------------
tk="$stage/ps3recomp"
if [ -n "$TOOLKIT" ]; then
    mkdir -p "$tk"
    (cd "$TOOLKIT" && tar --exclude=.git --exclude='./build' --exclude='./build-*' --exclude=__pycache__ \
        --exclude=.ruff_cache --exclude=fw_spu --exclude=gamedata --exclude=scratch -cf - .) | tar -xf - -C "$tk"
else
    git clone -q --filter=blob:none "$UPSTREAM" "$tk"
    git -C "$tk" checkout -q "$BASE"
    git -C "$tk" apply "$ROOT/work/patches/ps3recomp.patch"
    rm -rf "$tk/.git"
fi
if [ ! -f "$tk/libs/thirdparty/imgui/imgui.cpp" ]; then
    rm -rf "$tk/libs/thirdparty/imgui"
    git clone -q --depth 1 --branch "$IMGUI_TAG" https://github.com/ocornut/imgui.git "$tk/libs/thirdparty/imgui"
fi
rm -rf "$tk/libs/thirdparty/imgui/.git"
if find "$tk" -type f \( -iname 'eboot*' -o -iname '*.elf' -o -iname '*.self' -o -iname '*.psarc' -o -iname '*.sprx' \) | grep .; then
    echo "make_kit: game-like files in the toolkit copy" >&2; exit 1
fi

# ---- launchers --------------------------------------------------------------
K="$ROOT/scripts/kit"
cp "$K/build-from-my-disc.sh" "$stage/"
case "$PLAT" in
    macos)   cp "$K/build-from-my-disc.command" "$stage/" ;;
    windows) cp "$K/build-from-my-disc.ps1" "$K/build-from-my-disc.bat" "$stage/" ;;
esac
chmod +x "$stage"/build-from-my-disc.sh "$stage"/build-from-my-disc.command 2>/dev/null || true
case "$PLAT" in
    linux)   start="./build-from-my-disc.sh <pasta do dump>" ;;
    macos)   start="build-from-my-disc.command (duplo clique)" ;;
    windows) start="build-from-my-disc.bat (duplo clique)" ;;
esac
cat > "$stage/LEIA-ME.txt" <<EOF
inFAMOUS 2 -- kit de build ($PLAT, $ver)

Este kit NAO contem o jogo. Ele compila o port a partir do SEU dump do disco
(BCUS98125, v01.00), na sua maquina. Nada do que ele gera pode ser distribuido.

1. Dump do seu disco, com PS3_GAME/USRDIR/EBOOT.elf descriptografado
   (RPCS3: Utilities > Decrypt PS3 Binaries) e o firmware do PS3 instalado no RPCS3.
2. Rode: $start
   Opcoes: --coop (mod de co-op / tela dividida), --check (so confere).
3. No fim aparece o Jogar (Jogar.sh / Jogar.command / Jogar.bat).

Detalhes: README.md, secao "Como jogar". English: README.md, "Playing".
EOF

# ---- archive ----------------------------------------------------------------
if [ "$PLAT" = windows ]; then
    (cd "$OUT" && rm -f "$name.zip" && python3 -c 'import shutil, sys; shutil.make_archive(sys.argv[1], "zip", ".", sys.argv[1])' "$name")
    echo "$OUT/$name.zip"
else
    tar -C "$OUT" -czf "$OUT/$name.tar.gz" "$name"
    echo "$OUT/$name.tar.gz"
fi
