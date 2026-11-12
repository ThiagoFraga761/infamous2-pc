#!/usr/bin/env bash
# Configure and build the port.
#
#   scripts/build.sh          work/port/build-vk, the Vulkan build you play
#   scripts/build.sh --tests  work/port/build too, the headless build tests use
#   scripts/build.sh --coop   with the co-op / split-screen mod (INFAMOUS_COOP=1
#                             in the environment does the same; docs/coop/MOD_BUILD.md)
#
# The lifted PPU code compiles with clang++ (work/port/tools/ppu_cxx.sh) in
# chunks of about 2 GB each, so the default is four jobs, and on systemd hosts
# the build runs in a 14 GB memory scope with no swap: a wide parallel build
# can exhaust RAM and take the desktop down. PORT_PPU_GCC=1 compiles them with
# GCC instead, ~5 GB a chunk, and two jobs. JOBS=<n>, PORT_SPU_MARCH=<march>
# and PORT_PPU_MARCH=<march> override (x86-64-v3 for a CPU without AVX-512,
# PORT_PPU_MARCH= empty for one without AVX2; the port checks at start-up that
# the CPU has what it was built for).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DIR="${PS3RECOMP_DIR:-$ROOT/ps3recomp}"
PORT="$ROOT/work/port"
if [ -n "${PORT_PPU_GCC:-}" ]; then JOBS="${JOBS:-2}"; else JOBS="${JOBS:-4}"; fi
MARCH="${PORT_SPU_MARCH-x86-64-v4}"   # set but empty: the compiler default
# The RSX backend: Vulkan on Linux and Windows (MinGW); macOS has only Metal,
# which the toolkit builds on its own there. PORT_RSX_VULKAN=OFF overrides.
case "$(uname -s)" in Darwin) VK="${PORT_RSX_VULKAN:-OFF}" ;; *) VK="${PORT_RSX_VULKAN:-ON}" ;; esac
COOP=OFF; TESTS=0
case "${INFAMOUS_COOP:-}" in 1|ON|on|yes) COOP=ON ;; esac
for a in "$@"; do
    case "$a" in
        --coop)  COOP=ON ;;
        --tests) TESTS=1 ;;
        *) echo "build.sh: unknown option $a" >&2; exit 2 ;;
    esac
done

[ -f "$ROOT/work/src/recomp/ppu_recomp.h" ] || { echo "nothing lifted yet -- run scripts/lift.sh" >&2; exit 1; }

configure() {   # <build dir> <vulkan ON|OFF>
    cmake -S "$PORT" -B "$1" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DPS3RECOMP_DIR="$DIR" -DRECOMP_DIR="$ROOT/work/src/recomp" -DSPU_DIR="$PORT/spu" \
        -DPS3RECOMP_RSX_VULKAN="$2" -DPORT_SPU_MARCH="$MARCH" -DINFAMOUS_COOP="$COOP" \
        ${PORT_PPU_MARCH+-DPORT_PPU_MARCH="$PORT_PPU_MARCH"} \
        -DCMAKE_C_COMPILER_LAUNCHER="$PORT/tools/spu_cc.sh" \
        -DCMAKE_CXX_COMPILER_LAUNCHER="$PORT/tools/ppu_cxx.sh"
}
build() {
    if command -v systemd-run >/dev/null && systemd-run --user --scope -q true 2>/dev/null; then
        systemd-run --user --scope -q -p MemoryMax=14G -p MemorySwapMax=0 nice -n 10 \
            cmake --build "$1" -j "$JOBS"
    else
        nice -n 10 cmake --build "$1" -j "$JOBS"
    fi
}

configure "$PORT/build-vk" "$VK"
build "$PORT/build-vk"
if [ "$TESTS" = 1 ]; then
    configure "$PORT/build" OFF
    build "$PORT/build"
fi
echo "built: work/port/build-vk/MyGameRecomp (co-op mod $COOP) -- run work/play.sh"
