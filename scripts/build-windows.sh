#!/usr/bin/env bash
# Cross-compile the Windows build of the port from Linux with MinGW-w64.
#
#   scripts/build-windows.sh [--coop|--no-coop] [--deps-only]
#
# Output: work/port/build-win/MyGameRecomp.exe; work/port/build-win/dist/ has it with
# the DLLs it needs (SDL2, libpng, zlib) and Jogar.bat, ready to put beside disc/.
# Co-op is on by default here (INFAMOUS_COOP=0 or --no-coop turns it off).
#
# Same rules as scripts/build.sh: the lifted code compiles with clang aimed at
# MinGW (tools/ppu_cxx.sh) in a 14 GB memory scope, JOBS (default 4) jobs, and
# the whole thing under `flock -x /tmp/infamous-build.lock` so two builds never
# run together. Needs (Fedora): mingw64-gcc-c++ mingw64-zlib mingw64-libpng
# mingw64-winpthreads-static mingw64-pkg-config clang cmake ninja-build, and the
# host's vulkan-headers (the backend loads vulkan-1.dll at run time, so no
# Windows Vulkan import library is needed).
#
# Two libraries Fedora does not package for MinGW come from work/build-deps/
# (ignored by git): the official SDL2 MinGW release (sha256 pinned below, the
# same bytes from github.com and libsdl.org) and glslang built from source
# (guest shader programs). Downloads are only unpacked, never executed.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DIR="${PS3RECOMP_DIR:-$ROOT/ps3recomp}"
PORT="$ROOT/work/port"
DEPS="$ROOT/work/build-deps"
BUILD="$PORT/build-win"
JOBS="${JOBS:-4}"
MARCH="${PORT_SPU_MARCH-x86-64-v4}"
COOP=ON; DEPS_ONLY=0
case "${INFAMOUS_COOP:-}" in 0|OFF|off|no) COOP=OFF ;; esac
for a in "$@"; do
    case "$a" in
        --coop) COOP=ON ;; --no-coop) COOP=OFF ;; --deps-only) DEPS_ONLY=1 ;;
        *) echo "build-windows.sh: unknown option $a" >&2; exit 2 ;;
    esac
done

SDL_VER=2.30.12
SDL_SHA=dddafbf0705a8cbe1f97c69680886ce147ed4d38f1d04e03523681298e081b0f
GLSLANG_VER=16.2.0
GLSLANG_SHA=01985335785c97906a91afe3cb5ee015997696181ec6c125bab5555602ba08e2

die() { echo "build-windows.sh: $*" >&2; exit 1; }
need() { command -v "$1" >/dev/null || die "missing $1 -- $2"; }
need x86_64-w64-mingw32-g++ "sudo dnf install mingw64-gcc-c++"
need clang++ "sudo dnf install clang"
need cmake "sudo dnf install cmake"; need ninja "sudo dnf install ninja-build"
[ -f /usr/include/vulkan/vulkan.h ] || [ -n "${PS3RECOMP_VULKAN_INCLUDE_DIR:-}" ] || die "sudo dnf install vulkan-headers"
for p in mingw64-zlib mingw64-libpng mingw64-winpthreads-static; do
    rpm -q "$p" >/dev/null 2>&1 || ! command -v rpm >/dev/null || die "sudo dnf install $p"
done
[ -f "$ROOT/work/src/recomp/ppu_recomp.h" ] || die "nothing lifted yet -- run scripts/lift.sh"
[ -d "$DIR/libs" ] || die "toolkit not found at $DIR (PS3RECOMP_DIR=...)"

fetch() {   # <url> <sha256> <file>
    [ -f "$3" ] && [ "$(sha256sum "$3" | cut -c1-64)" = "$2" ] && return 0
    mkdir -p "$(dirname "$3")"; curl -sfL -o "$3.part" "$1" || die "download failed: $1"
    [ "$(sha256sum "$3.part" | cut -c1-64)" = "$2" ] || { rm -f "$3.part"; die "sha256 mismatch for $1"; }
    mv "$3.part" "$3"
}

deps() {
    local sdl="$DEPS/sdl2/SDL2-$SDL_VER/x86_64-w64-mingw32"
    if [ ! -f "$sdl/lib/libSDL2.dll.a" ]; then
        fetch "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VER/SDL2-devel-$SDL_VER-mingw.tar.gz" "$SDL_SHA" "$DEPS/dl/sdl2.tgz"
        rm -rf "$DEPS/sdl2"; mkdir -p "$DEPS/sdl2"; tar -xzf "$DEPS/dl/sdl2.tgz" -C "$DEPS/sdl2"
    fi
    if [ ! -f "$DEPS/prefix/lib/libglslang.a" ]; then
        fetch "https://github.com/KhronosGroup/glslang/archive/refs/tags/$GLSLANG_VER.tar.gz" "$GLSLANG_SHA" "$DEPS/dl/glslang.tgz"
        rm -rf "$DEPS/glslang-src" "$DEPS/glslang-build"; mkdir -p "$DEPS/glslang-src"
        tar -xzf "$DEPS/dl/glslang.tgz" -C "$DEPS/glslang-src"
        MINGW_EXTRA_PREFIXES="" cmake -S "$DEPS/glslang-src/glslang-$GLSLANG_VER" -B "$DEPS/glslang-build" -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE="$PORT/tools/mingw64.cmake" -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_INSTALL_PREFIX="$DEPS/prefix" -DENABLE_OPT=OFF -DENABLE_GLSLANG_BINARIES=OFF \
            -DBUILD_EXTERNAL=OFF -DENABLE_HLSL=ON -DGLSLANG_TESTS=OFF -DBUILD_SHARED_LIBS=OFF >/dev/null
        nice -n 10 cmake --build "$DEPS/glslang-build" -j "$JOBS" >/dev/null
        cmake --install "$DEPS/glslang-build" >/dev/null
    fi
    SDL_PREFIX="$sdl"
    # Only the Vulkan headers, never /usr/include itself: that is the host's libc,
    # and on a MinGW include path it redefines time_t, ssize_t and friends.
    if [ -z "${PS3RECOMP_VULKAN_INCLUDE_DIR:-}" ]; then
        mkdir -p "$DEPS/vk-include"
        ln -sfn /usr/include/vulkan "$DEPS/vk-include/vulkan"
        [ ! -d /usr/include/vk_video ] || ln -sfn /usr/include/vk_video "$DEPS/vk-include/vk_video"
        PS3RECOMP_VULKAN_INCLUDE_DIR="$DEPS/vk-include"
    fi
}

run_scoped() {
    if command -v systemd-run >/dev/null && systemd-run --user --scope -q true 2>/dev/null; then
        systemd-run --user --scope -q -p MemoryMax=14G -p MemorySwapMax=0 nice -n 10 "$@"
    else nice -n 10 "$@"; fi
}

main() {
    deps
    [ "$DEPS_ONLY" = 1 ] && { echo "deps ready in $DEPS"; return 0; }
    export MINGW_EXTRA_PREFIXES="$SDL_PREFIX;$DEPS/prefix"
    cmake -S "$PORT" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$PORT/tools/mingw64.cmake" \
        -DPS3RECOMP_DIR="$DIR" -DRECOMP_DIR="$ROOT/work/src/recomp" -DSPU_DIR="$PORT/spu" \
        -DPS3RECOMP_RSX_VULKAN=ON -DPS3RECOMP_VULKAN_INCLUDE_DIR="$PS3RECOMP_VULKAN_INCLUDE_DIR" \
        -DCMAKE_C_FLAGS="-isystem $SDL_PREFIX/include" -DCMAKE_CXX_FLAGS="-isystem $SDL_PREFIX/include" \
        -DPORT_SPU_MARCH="$MARCH" -DINFAMOUS_COOP="$COOP" -DINFAMOUS_MOD_UPSCALE=ON \
        ${PORT_PPU_MARCH+-DPORT_PPU_MARCH="$PORT_PPU_MARCH"} \
        -DCMAKE_C_COMPILER_LAUNCHER="$PORT/tools/spu_cc.sh" \
        -DCMAKE_CXX_COMPILER_LAUNCHER="$PORT/tools/ppu_cxx.sh"
    run_scoped cmake --build "$BUILD" -j "$JOBS"
    mkdir -p "$BUILD/dist"
    cp "$BUILD/MyGameRecomp.exe" "$BUILD/dist/"
    # The DLLs it imports that are not Windows' own (SDL2, libpng, zlib, ...), beside it, followed transitively.
    local todo=("$BUILD/MyGameRecomp.exe") f d dll
    while [ ${#todo[@]} -gt 0 ]; do
        f="${todo[0]}"; todo=("${todo[@]:1}")
        for d in $(x86_64-w64-mingw32-objdump -p "$f" | sed -n 's/^.*DLL Name: //p'); do
            [ -f "$BUILD/dist/$d" ] && continue
            for dll in "$SDL_PREFIX/bin/$d" "/usr/x86_64-w64-mingw32/sys-root/mingw/bin/$d"; do
                [ -f "$dll" ] && { cp "$dll" "$BUILD/dist/"; todo+=("$dll"); break; }
            done
        done
    done
    cp "$PORT/windows/play.bat" "$BUILD/dist/Jogar.bat"
    # Jogar.exe: the same start without a console window (a console takes the focus off the game and
    # raises the touch keyboard on a handheld). Jogar.bat stays as the fallback that shows the output.
    x86_64-w64-mingw32-gcc -Wall -Wextra -O2 -s -static -mwindows -municode "$PORT/windows/launcher.c" -o "$BUILD/dist/Jogar.exe"
    # FSR 4 (mods/upscale/upscale_fsr4.cpp): AMD's FSR SDK 2.4 DLLs (MIT, with their license.md), when they
    # were fetched into work/build-deps/amd-fsr-sdk-2.4.0, go in dist/fsr4/ where the mod looks first.
    if [ -f "$DEPS/amd-fsr-sdk-2.4.0/amd_fidelityfx_loader_vk.dll" ]; then
        mkdir -p "$BUILD/dist/fsr4"
        cp "$DEPS"/amd-fsr-sdk-2.4.0/amd_fidelityfx_*_vk.dll "$DEPS/amd-fsr-sdk-2.4.0/license.md" "$BUILD/dist/fsr4/"
        # AMD's DLLs import the Microsoft VC++ runtime (msvcp140, vcruntime140, vcruntime140_1; the rest is
        # Windows' own UCRT). Microsoft allows shipping those three beside the program (app-local
        # deployment), so a PC without the VC++ Redistributable still loads FSR 4: upscale_fsr4.cpp
        # searches fsr4/ before the system. work/build-deps/vcrt/ is filled from a Windows 11 System32
        # (copied once, never downloaded here); without it the kit needs the Redistributable.
        if [ -f "$DEPS/vcrt/vcruntime140_1.dll" ]; then
            cp "$DEPS"/vcrt/msvcp140.dll "$DEPS"/vcrt/vcruntime140.dll "$DEPS"/vcrt/vcruntime140_1.dll "$BUILD/dist/fsr4/"
        else
            echo "note: work/build-deps/vcrt/ missing: the kit's FSR 4 needs the VC++ Redistributable x64 on the PC"
        fi
    fi
    echo "built: work/port/build-win/MyGameRecomp.exe (co-op mod $COOP); with its DLLs in build-win/dist/"
    echo "the .exe holds the game's translated code: never commit it or share it"
}

exec 9>/tmp/infamous-build.lock
flock -x 9
main
