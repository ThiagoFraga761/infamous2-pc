#!/usr/bin/env bash
# Package infamous_join, the friend's client for online co-op: what a friend downloads to play
# in the host's world. Unlike the builder kit it is a binary -- and it can be one, because it
# has no game in it: work/port/join builds it from the co-op's own sources and Dear ImGui alone,
# and this script refuses to pack it unless join/check_no_lift.cmake passes on it again.
#
#   scripts/kit/make_join.sh <linux|windows|macos> <dir with infamous_join> <out dir>
#                            [--ffmpeg-src <FFmpeg source tree>] [--allow-gpl]
#
# Beside the binary: the shared libraries it needs that a friend's machine may not have
# (FFmpeg's libavcodec/libavutil, libopus, SDL2), in lib/ (Linux, macOS: the binary's rpath) or
# next to the .exe (Windows); a launcher; LEIA-ME.txt with how to use it and the licences.
# FFmpeg is LGPL only when built without --enable-gpl: the packed libavcodec must say "LGPL"
# (infamous_join --version), or the script stops -- an FFmpeg with x264 in it (a distribution's)
# is GPL and not for handing out with this. --allow-gpl packs it anyway, for your own machines.
# Dynamic libraries on purpose: LGPL lets the friend swap them.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
PLAT="${1:?linux|windows|macos}"; BUILD="${2:?dir with infamous_join}"; OUT="${3:?out dir}"; shift 3
FFSRC=""; ALLOW_GPL=0
while [ $# -gt 0 ]; do
    case "$1" in
        --ffmpeg-src) FFSRC="$(cd "${2:?}" && pwd)"; shift 2 ;;
        --allow-gpl) ALLOW_GPL=1; shift ;;
        *) echo "unknown option $1" >&2; exit 2 ;;
    esac
done
case "$PLAT" in linux|windows|macos) ;; *) echo "platform: linux, windows or macos" >&2; exit 2 ;; esac
exe=infamous_join; [ "$PLAT" = windows ] && exe=infamous_join.exe
BIN="$(cd "$BUILD" && pwd)/$exe"
[ -x "$BIN" ] || { echo "make_join: no $BIN (build work/port/join first)" >&2; exit 1; }

# ---- nothing of the game, checked again on what goes out -------------------------------------
cmake -DBIN="$BIN" -DNM="$(command -v nm || true)" -P "$ROOT/work/port/join/check_no_lift.cmake"

ver=$(git -C "$ROOT" describe --tags --always --dirty 2>/dev/null || echo dev)
name="infamous2-join-$PLAT-$ver"
mkdir -p "$OUT"; OUT="$(cd "$OUT" && pwd)"
stage="$OUT/$name"
rm -rf "$stage"; mkdir -p "$stage"
cp "$BIN" "$stage/"

# ---- the libraries -----------------------------------------------------------------------------
want='lib(avcodec|avutil|swresample|opus|SDL2)'
case "$PLAT" in
linux)
    mkdir -p "$stage/lib"
    ldd "$BIN" | awk '/=>/ { print $3 }' | grep -E "/$want[^/]*\.so" | while read -r so; do
        cp -L "$so" "$stage/lib/$(basename "$so")"
    done
    command -v patchelf >/dev/null && patchelf --set-rpath '$ORIGIN/lib' "$stage/$exe" || true
    ;;
macos)
    mkdir -p "$stage/lib"
    # the dylibs and the dylibs they pull in among themselves (avcodec -> avutil), by install name
    todo=$(otool -L "$BIN" | awk 'NR > 1 { print $1 }' | grep -E "$want" || true)
    seen=""
    while [ -n "$todo" ]; do
        next=""
        for d in $todo; do
            case " $seen " in *" $d "*) continue ;; esac
            seen="$seen $d"
            src="$d"
            [ -f "$src" ] || src=$(find /opt/homebrew/lib /usr/local/lib "${FFMPEG_PREFIX:-/nonexistent}/lib" -name "$(basename "$d")" 2>/dev/null | head -1)
            [ -f "$src" ] || { echo "make_join: cannot find $d" >&2; exit 1; }
            cp -L "$src" "$stage/lib/$(basename "$d")"
            chmod u+w "$stage/lib/$(basename "$d")"
            next="$next $(otool -L "$src" | awk 'NR > 1 { print $1 }' | grep -E "$want" || true)"
        done
        todo="$next"
    done
    for d in $seen; do
        b=$(basename "$d")
        install_name_tool -change "$d" "@rpath/$b" "$stage/$exe"
        install_name_tool -id "@rpath/$b" "$stage/lib/$b"
        for o in $seen; do install_name_tool -change "$o" "@rpath/$(basename "$o")" "$stage/lib/$b" 2>/dev/null || true; done
        install_name_tool -add_rpath "@loader_path" "$stage/lib/$b" 2>/dev/null || true
    done
    otool -l "$stage/$exe" | grep -q "@executable_path/lib" || install_name_tool -add_rpath "@executable_path/lib" "$stage/$exe"
    # changed binaries need a signature again on arm64 (ad hoc is what runs locally)
    codesign --force -s - "$stage/lib/"*.dylib "$stage/$exe"
    ;;
windows)
    # MSYS2's ldd reads PE imports; everything not from Windows itself goes beside the .exe
    ldd "$BIN" | awk '/=>/ { print $3 }' | grep -viE '/(c/)?windows/' | while read -r dll; do
        [ -f "$dll" ] && cp "$dll" "$stage/"
    done
    ;;
esac

# ---- the licence of the FFmpeg inside -----------------------------------------------------------
info=""
if [ "$PLAT" != macos ] || [ -z "${SKIP_RUN:-}" ]; then
    case "$PLAT" in
        linux) info=$(LD_LIBRARY_PATH="$stage/lib" "$stage/$exe" --version 2>/dev/null || true) ;;
        macos) info=$("$stage/$exe" --version 2>/dev/null || true) ;;
        windows) info=$(cd "$stage" && "./$exe" --version 2>/dev/null || true) ;;
    esac
fi
lic=$(printf '%s\n' "$info" | sed -n 's/^libavcodec [^,]*, //p' | head -1)
if printf '%s' "$lic" | grep -q GPL && ! printf '%s' "$lic" | grep -q LGPL; then
    if [ "$ALLOW_GPL" != 1 ]; then
        echo "make_join: this libavcodec is $lic (built with --enable-gpl): not for handing out." >&2
        echo "  Build FFmpeg without GPL parts (the CI's 'join' job shows how) or pass --allow-gpl for your own use." >&2
        rm -rf "$stage"; exit 1
    fi
    echo "make_join: WARNING: GPL libavcodec packed (--allow-gpl): keep this package to yourself" >&2
fi
[ -n "$info" ] || echo "make_join: could not run the packed binary to read its libraries' licences" >&2
if [ -n "$FFSRC" ]; then
    for f in COPYING.LGPLv2.1 COPYING.LGPLv3 LICENSE.md; do [ -f "$FFSRC/$f" ] && cp "$FFSRC/$f" "$stage/FFMPEG-$f"; done
fi

# ---- launchers and the note --------------------------------------------------------------------
case "$PLAT" in
linux)
    cat > "$stage/Jogar-Online.sh" <<'EOF'
#!/bin/sh
# infamous_join: the host's world in this window. ./Jogar-Online.sh [ip[:porta]#CODIGO]
cd "$(dirname "$0")" && exec ./infamous_join "$@"
EOF
    chmod +x "$stage/Jogar-Online.sh" "$stage/$exe" ;;
macos)
    cat > "$stage/Jogar-Online.command" <<'EOF'
#!/bin/sh
cd "$(dirname "$0")" && xattr -dr com.apple.quarantine . 2>/dev/null; exec ./infamous_join "$@"
EOF
    chmod +x "$stage/Jogar-Online.command" "$stage/$exe" ;;
windows)
    printf '@echo off\r\ncd /d "%%~dp0"\r\ninfamous_join.exe %%*\r\n' > "$stage/Jogar-Online.bat" ;;
esac
launcher=$(cd "$stage" && ls Jogar-Online.* | head -1)
cat > "$stage/LEIA-ME.txt" <<EOF
inFAMOUS 2 -- cliente do co-op online ($PLAT, $ver)

Isto NAO e o jogo e nao contem nada dele: e so a janela do convidado. O host roda o jogo
(compilado do disco dele) e voce joga como o segundo Cole no mundo dele, vendo a imagem do P2
e ouvindo o som do jogo.

1. O host abre o painel Online (F2 no jogo), clica em Hospedar e depois em Copiar: vem o
   endereco e o codigo juntos (ex.: 100.94.17.13#K7QX-M2PD).
2. Rode $launcher e cole isso no campo de endereco do painel (ou passe na linha de comando).
   O codigo fica guardado em user/settings.ini; da proxima vez basta abrir.
3. Longe de casa: os dois na mesma tailnet do Tailscale e a porta UDP 47100-47101 liberada.

Controle, ou teclado e mouse. Painel: F2/Esc, Guide, touchpad, ou Select+Triangulo segurados.
F11 tela cheia. A versao precisa casar com a do host (protocolo $(printf '%s' "$info" | sed -n 's/^infamous_join if2-[^-]*-//p' | head -1)).

Licencas: FFmpeg (libavcodec/libavutil) sob LGPL, ligado dinamicamente -- as bibliotecas em
lib/ (ou ao lado do .exe) podem ser trocadas por outras do mesmo ABI; fonte em
https://ffmpeg.org/download.html. Opus: BSD-3-Clause. SDL2: zlib. Dear ImGui: MIT.
$(printf '%s\n' "$info" | sed 's/^/  /')
EOF

# ---- archive ------------------------------------------------------------------------------------
if [ "$PLAT" = windows ]; then
    (cd "$OUT" && rm -f "$name.zip" && python3 -c 'import shutil, sys; shutil.make_archive(sys.argv[1], "zip", ".", sys.argv[1])' "$name")
    echo "$OUT/$name.zip"
else
    tar -C "$OUT" -czf "$OUT/$name.tar.gz" "$name"
    echo "$OUT/$name.tar.gz"
fi
