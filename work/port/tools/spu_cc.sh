#!/usr/bin/env bash
# CMAKE_C_COMPILER_LAUNCHER for the port: the lifted SPU sources (and the two
# runtime files built with them) go to clang, everything else to the compiler
# CMake chose. clang keeps the SPU helpers' vectors in registers where GCC
# spills them: inFAMOUS 2's lighting kernel runs ~1.3x faster. GCC-only
# --param options are dropped on the way.
# spu_cold.c's fast fix-up path must leave the upper halves of the vector
# registers alone, and clang puts a vzeroupper before the ret of a function
# that used ymm; its self-test falls back to the full thunk without this.
spu=0 cold=0
# MinGW-w64, cross (x86_64-w64-mingw32-gcc, tools/mingw64.cmake) or native (MSYS2's gcc)
mingw=0; case "$("$1" -dumpmachine 2>/dev/null)" in *mingw*) mingw=1 ;; esac
for a in "$@"; do
    case "$a" in
        # MinGW GCC cannot keep a 64-byte stack alignment for zmm spills (GCC bug
        # 54412: vmovdqa64 to a misaligned slot, a #GP in the animation kernels), so
        # the port's wide-vector kernels go to clang there as well.
        */work/port/*_native.c) [ "$mingw" = 1 ] && spu=1 ;;
        */runtime/spu/spu_cold.c) spu=1 cold=1 ;;
        */port/spu/*.c|*/runtime/spu/spu_dispatch_mt.c) spu=1 ;;
    esac
done
if [ "$spu" = 1 ] && [ -z "${PORT_SPU_GCC:-}" ]; then
    # A MinGW-w64 cross build: clang aimed at the MinGW target, or the objects
    # come out as Linux ones and do not link (MSYS2's own clang already targets it).
    target=()
    # -fno-zero-initialized-in-bss: the header's selectany gates (spu_context.h)
    # must land in the same section GCC puts them in (.data$name), or the
    # linker sees two definitions instead of one merged. -femulated-tls: as the
    # GCC-built units have it; Windows' own TLS does not honour the 64-byte
    # alignment of the kernels' _Thread_local zmm tables (a #GP in vmovdqa64).
    if [ "$mingw" = 1 ]; then
        target=(-fno-zero-initialized-in-bss -femulated-tls)
        case "$1" in *-w64-mingw32-gcc) target=(--target="$(basename "$1" | sed 's/-gcc$//')" "${target[@]}") ;; esac
    fi
    shift
    args=()
    for a in "$@"; do
        case "$a" in --param=*) ;; *) args+=("$a") ;; esac
    done
    [ "$cold" = 1 ] && args=(-mllvm -x86-use-vzeroupper=0 "${args[@]}")
    exec clang "${target[@]}" "${args[@]}"
fi
exec "$@"
