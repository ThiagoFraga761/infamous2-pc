#!/usr/bin/env bash
# inFAMOUS 2 -- build the game from YOUR OWN disc dump, on this machine.
#
#   ./build-from-my-disc.sh [options] <game folder>
#
#   <game folder>  your dump: the folder that holds PS3_GAME/ (or PS3_GAME/
#                  itself, or its USRDIR/). PS3_GAME/USRDIR/EBOOT.elf must be the
#                  DECRYPTED executable (RPCS3: Utilities > Decrypt PS3 Binaries).
#   --eboot <file> the decrypted executable, if it is somewhere else (it is copied
#                  to PS3_GAME/USRDIR/EBOOT.elf, where the game looks for it)
#   --coop         with the co-op / split-screen mod
#   --jobs <n>     parallel compile jobs (default: from free RAM)
#   --check        only check the dump and the tools, build nothing
#   --lift-only    translate, but leave the compile for a later run
#   --force        go on with an executable that is not BCUS98125 01.00
#
# What it does: checks the tools, checks your EBOOT.elf, translates the game's
# code from it into work/ (the lift), compiles the executable, and leaves a
# launcher (Jogar.sh / Jogar.command / Jogar.bat) next to this script. The
# translated code is the game's: it stays on this machine, never share it.
#
# Linux, macOS, and Windows from the MSYS2 UCRT64 shell (build-from-my-disc.ps1
# sets that up). Docs: README.md, "Como jogar" / "Playing".
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
if [ -d "$HERE/scripts" ] && [ -d "$HERE/work/port" ]; then ROOT="$HERE"      # the kit
else ROOT="$(cd "$HERE/../.." && pwd)"; fi                                    # scripts/kit in the repository
EXPECT=bd4569d249e901449f2e0f6e3a289387af48cb02f637ba8ef950c13c5eb8c2a0   # BCUS98125 01.00 EBOOT.elf

say()  { printf '\n==> %s\n' "$*"; }
note() { printf '    %s\n' "$*"; }
die()  { printf '\nERRO / ERROR: %s\n' "$*" >&2; exit 1; }

case "$(uname -s)" in
    Linux)  OS=linux ;;
    Darwin) OS=macos ;;
    MINGW*|MSYS*|UCRT64*|CLANG64*|*_NT*) OS=windows ;;
    *) die "unsupported system $(uname -s)" ;;
esac

GAME="" EBOOT_IN="" COOP=0 JOBS_ARG="" CHECK_ONLY=0 FORCE=0 LIFT_ONLY=0
while [ $# -gt 0 ]; do
    case "$1" in
        --coop)  COOP=1; shift ;;
        --jobs)  JOBS_ARG="${2:?--jobs needs a number}"; shift 2 ;;
        --eboot) EBOOT_IN="${2:?--eboot needs a file}"; shift 2 ;;
        --check) CHECK_ONLY=1; shift ;;
        --lift-only) LIFT_ONLY=1; shift ;;
        --force) FORCE=1; shift ;;
        -h|--help) sed -n '2,25p' "$0"; exit 0 ;;
        -*) die "unknown option $1 (--help)" ;;
        *)  [ -z "$GAME" ] || die "one game folder only"; GAME="$1"; shift ;;
    esac
done
[ -n "$GAME" ] || die "no game folder given. Usage: $0 [--coop] <folder with PS3_GAME>"
if [ "$OS" = windows ] && command -v cygpath >/dev/null; then
    GAME="$(cygpath -u "$GAME")"
    [ -z "$EBOOT_IN" ] || EBOOT_IN="$(cygpath -u "$EBOOT_IN")"
fi

# ---- 1. the dump ------------------------------------------------------------
say "1/5  The game dump"
[ -d "$GAME" ] || die "$GAME is not a folder"
GAME="$(cd "$GAME" && pwd)"
case "$(basename "$GAME")" in
    USRDIR)   GAME="$(cd "$GAME/../.." && pwd)" ;;
    PS3_GAME) GAME="$(cd "$GAME/.." && pwd)" ;;
esac
if [ ! -d "$GAME/PS3_GAME" ]; then
    # RPCS3's games folder: <games>/BCUS98125/PS3_GAME
    for d in "$GAME"/BCUS98125 "$GAME"/*/; do
        [ -d "$d/PS3_GAME" ] && { GAME="$(cd "$d" && pwd)"; break; }
    done
fi
[ -d "$GAME/PS3_GAME/USRDIR" ] || die "no PS3_GAME/USRDIR in $GAME -- point at the folder of your disc dump"
USR="$GAME/PS3_GAME/USRDIR"
note "game folder: $GAME"
if [ -f "$GAME/PS3_GAME/PARAM.SFO" ] && ! grep -aq BCUS98125 "$GAME/PS3_GAME/PARAM.SFO"; then
    note "warning: PARAM.SFO does not say BCUS98125 (the US disc this port is made for)"
fi

magic() { od -An -tx1 -N4 "$1" 2>/dev/null | tr -d ' \n'; }
sha256() { if command -v sha256sum >/dev/null; then sha256sum "$1" | cut -c1-64; else shasum -a 256 "$1" | cut -c1-64; fi; }

ELF=""
for c in "$EBOOT_IN" "$USR/EBOOT.elf" "$USR/EBOOT.BIN"; do
    [ -n "$c" ] && [ -f "$c" ] || continue
    case "$(magic "$c")" in
        7f454c46) ELF="$c"; break ;;
        53434500) note "$(basename "$c"): still encrypted (a SELF)" ;;
        *)        note "$(basename "$c"): not an executable" ;;
    esac
done
if [ -z "$ELF" ]; then
    die "no decrypted executable. The disc's EBOOT.BIN is encrypted and this kit has no keys:
       open RPCS3, Utilities > Decrypt PS3 Binaries, pick $USR/EBOOT.BIN,
       and save the result as $USR/EBOOT.elf. Then run this again."
fi
got="$(sha256 "$ELF")"
if [ "$got" != "$EXPECT" ]; then
    msg="$(basename "$ELF") is not the BCUS98125 version 01.00 executable (sha256 $got).
       The port is made for that exact executable; another one builds but does not run."
    [ "$FORCE" = 1 ] && note "warning: $msg" || die "$msg
       (--force to build anyway)"
else
    note "executable: $ELF (BCUS98125 01.00, sha256 ok)"
fi
if [ "$ELF" != "$USR/EBOOT.elf" ]; then
    cp "$ELF" "$USR/EBOOT.elf" || die "cannot write $USR/EBOOT.elf"
    note "copied to $USR/EBOOT.elf (where the game looks for it)"
    ELF="$USR/EBOOT.elf"
fi

# ---- 2. the tools -----------------------------------------------------------
say "2/5  Tools"
missing=()
have() { command -v "$1" >/dev/null 2>&1; }
ver_ge() { [ "$(printf '%s\n%s\n' "$2" "$1" | sort -V | head -1)" = "$2" ]; }
CXX_PROBE=""
for c in c++ g++ clang++; do have "$c" && { CXX_PROBE="$c"; break; }; done
has_header() { [ -n "$CXX_PROBE" ] && printf '#include <%s>\nint main(){return 0;}\n' "$1" | "$CXX_PROBE" -x c++ -fsyntax-only - >/dev/null 2>&1; }

have cmake || missing+=("cmake")
if have cmake; then
    v="$(cmake --version | head -1 | awk '{print $3}')"
    ver_ge "$v" 3.20 || missing+=("cmake >= 3.20 (have $v)")
fi
have ninja || missing+=("ninja")
PYBIN=""
for p in python3 python; do have "$p" && "$p" -c 'import sys; sys.exit(sys.version_info < (3, 9))' 2>/dev/null && { PYBIN="$p"; break; }; done
[ -n "$PYBIN" ] || missing+=("python >= 3.9")
[ -n "$PYBIN" ] && ! "$PYBIN" -c 'import venv, ensurepip' 2>/dev/null && missing+=("python venv module (Debian/Ubuntu: python3-venv)")
[ -n "$CXX_PROBE" ] || missing+=("a C/C++ compiler")
if ! have clang++; then
    if [ "$OS" = macos ]; then missing+=("clang (Xcode command line tools: xcode-select --install)")
    else note "no clang++: the translated code compiles with GCC instead (slower, ~5 GB of RAM per job)"; export PORT_PPU_GCC=1; fi
fi
if [ "$OS" != macos ]; then
    has_header vulkan/vulkan.h || missing+=("Vulkan headers")
    has_header glslang/Include/glslang_c_interface.h || missing+=("glslang (development files)")
fi
has_header SDL2/SDL.h || { [ "$OS" = macos ] && have brew && [ -d "$(brew --prefix 2>/dev/null)/include/SDL2" ]; } || missing+=("SDL2 (development files)")

if [ ${#missing[@]} -gt 0 ]; then
    printf '\nMissing / faltando:\n' >&2
    printf '  - %s\n' "${missing[@]}" >&2
    printf '\nInstall / instale:\n' >&2
    case "$OS" in
        linux)
            if have dnf; then echo "  sudo dnf install gcc gcc-c++ clang cmake ninja-build python3 SDL2-devel vulkan-headers vulkan-loader-devel glslang-devel libpng-devel" >&2
            elif have apt-get; then echo "  sudo apt install build-essential clang cmake ninja-build python3 python3-venv libsdl2-dev libvulkan-dev glslang-dev glslang-tools libpng-dev" >&2
            elif have pacman; then echo "  sudo pacman -S --needed base-devel clang cmake ninja python sdl2 vulkan-headers vulkan-icd-loader glslang libpng" >&2
            else echo "  a C/C++ compiler (clang), cmake, ninja, python3, SDL2, Vulkan headers and loader, glslang -- with their development files" >&2; fi ;;
        macos)
            echo "  xcode-select --install" >&2
            echo "  brew install cmake ninja sdl2 glslang spirv-cross python libpng   (https://brew.sh)" >&2 ;;
        windows)
            echo "  pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,clang,cmake,ninja,python,SDL2,vulkan-headers,vulkan-loader,glslang,libpng}" >&2
            echo "  (build-from-my-disc.ps1 does this for you)" >&2 ;;
    esac
    exit 1
fi
note "cmake, ninja, $PYBIN, compilers, SDL2$([ "$OS" != macos ] && echo ", Vulkan, glslang"): ok"

# CPU level: the translated code is built for what this CPU has.
if [ "$OS" = macos ] && [ "$(uname -m)" = arm64 ]; then
    note "Apple Silicon: arm64 build, Metal backend (never tested by the port's authors)"
else
    flags=""
    if [ -r /proc/cpuinfo ]; then flags="$(grep -m1 '^flags' /proc/cpuinfo)"
    elif [ "$OS" = macos ]; then flags="$(sysctl -n machdep.cpu.features machdep.cpu.leaf7_features 2>/dev/null | tr 'A-Z' 'a-z')"; fi
    cpu() { case " $flags " in *" $1 "*) return 0 ;; esac; return 1; }
    if [ -n "${PORT_SPU_MARCH+set}" ]; then :   # chosen by hand
    elif cpu avx512f && cpu avx512dq && cpu avx512bw && cpu avx512vl; then PORT_SPU_MARCH=x86-64-v4
    elif cpu avx2 && cpu fma; then PORT_SPU_MARCH=x86-64-v3
    else
        PORT_SPU_MARCH=""; export PORT_PPU_MARCH="${PORT_PPU_MARCH-}"
        note "CPU without AVX2: baseline x86-64 build (slow)"
    fi
    export PORT_SPU_MARCH
    note "CPU: SPU code for ${PORT_SPU_MARCH:-baseline x86-64}"
fi

# RAM decides the job count: ~2-3 GB per translated chunk with clang.
mem_gb=0
if [ -r /proc/meminfo ]; then mem_gb=$(( $(awk '/^MemTotal/ {print $2}' /proc/meminfo) / 1048576 ))
elif [ "$OS" = macos ]; then mem_gb=$(( $(sysctl -n hw.memsize) / 1073741824 )); fi
if [ -n "$JOBS_ARG" ]; then export JOBS="$JOBS_ARG"
elif [ "$mem_gb" -gt 0 ]; then
    j=$(( (mem_gb - 4) / 3 )); [ "$j" -lt 1 ] && j=1; [ "$j" -gt 8 ] && j=8
    [ -n "${PORT_PPU_GCC:-}" ] && j=$(( (mem_gb - 4) / 6 )) && [ "$j" -lt 1 ] && j=1
    export JOBS="$j"
fi
[ "$mem_gb" -gt 0 ] && [ "$mem_gb" -lt 12 ] && note "warning: ${mem_gb} GB of RAM; the build wants ~14 GB free and may run out"
note "RAM ${mem_gb:-?} GB -> ${JOBS:-4} compile job(s)"

free_gb=$(df -Pk "$ROOT" | awk 'NR == 2 {print int($4 / 1048576)}')
[ "${free_gb:-99}" -lt 6 ] && die "only ${free_gb} GB free in $ROOT; the translation and the build need ~6 GB"

[ "$CHECK_ONLY" = 1 ] && { say "Check done: everything is in place."; exit 0; }

# ---- 3. toolkit and Python --------------------------------------------------
say "3/5  Toolkit (ps3recomp) and Python packages"
if [ -d "$ROOT/ps3recomp/tools" ]; then
    export PS3RECOMP_DIR="$ROOT/ps3recomp"
    note "bundled toolkit: $PS3RECOMP_DIR"
else
    note "no bundled toolkit: fetching it (scripts/setup.sh)"
    "$ROOT/scripts/setup.sh"
fi
VENV="$ROOT/.venv"
if [ ! -d "$VENV" ]; then "$PYBIN" -m venv "$VENV"; fi
PY="$VENV/bin/python"; [ -x "$PY" ] || PY="$VENV/Scripts/python.exe"
"$PY" -m pip install --quiet --disable-pip-version-check -r "${PS3RECOMP_DIR:-$ROOT/ps3recomp}/requirements.txt" \
    || die "pip could not install the toolkit's Python packages (needs the internet once)"
export PYTHON="$PY"

# The game folder the launcher runs from: disc/ -> your dump.
if [ -L "$ROOT/disc" ] || [ ! -e "$ROOT/disc" ]; then
    rm -f "$ROOT/disc"
    if [ "$OS" = windows ]; then
        cmd //c mklink /J "$(cygpath -w "$ROOT/disc")" "$(cygpath -w "$GAME")" >/dev/null || die "cannot link disc -> $GAME"
    else
        ln -s "$GAME" "$ROOT/disc"
    fi
elif [ "$(cd "$ROOT/disc" && pwd -P)" != "$(cd "$GAME" && pwd -P)" ]; then
    die "$ROOT/disc already exists and is not $GAME; move it away first"
fi
note "disc -> $GAME"

# ---- 4. the lift ------------------------------------------------------------
say "4/5  Translating the game's code from your EBOOT.elf (a few minutes)"
stamp="$ROOT/work/src/recomp/.lifted-from"
if [ -f "$ROOT/work/src/recomp/ppu_recomp.h" ] && [ -f "$stamp" ] &&
   [ "$(cat "$stamp")" = "$got $(cat "$ROOT/work/patches/ps3recomp.patch" | cksum)" ]; then
    note "already translated from this executable with this toolkit: skipped"
else
    "$ROOT/scripts/lift.sh" "$ELF"
    echo "$got $(cat "$ROOT/work/patches/ps3recomp.patch" | cksum)" > "$stamp"
fi

[ "$LIFT_ONLY" = 1 ] && { say "Translated. Run this again without --lift-only to compile."; exit 0; }

# ---- 5. the build -----------------------------------------------------------
say "5/5  Compiling (the first time takes a long while: the translated code is big)"
build_args=()
[ "$COOP" = 1 ] && build_args+=(--coop)
"$ROOT/scripts/build.sh" ${build_args[@]+"${build_args[@]}"}

BIN="$ROOT/work/port/build-vk/MyGameRecomp"
[ "$OS" = windows ] && BIN="$BIN.exe"
[ -f "$BIN" ] || die "the build finished without $BIN"

# ---- the launcher -----------------------------------------------------------
case "$OS" in
    linux)
        cat > "$ROOT/Jogar.sh" <<'EOF'
#!/usr/bin/env bash
# inFAMOUS 2 -- play. --play skips the port's menu, --title goes to the game's title screen.
exec "$(cd "$(dirname "$0")" && pwd)/work/play.sh" "$@"
EOF
        chmod +x "$ROOT/Jogar.sh"; LAUNCH="$ROOT/Jogar.sh" ;;
    macos)
        cat > "$ROOT/Jogar.command" <<'EOF'
#!/usr/bin/env bash
# inFAMOUS 2 -- play (macOS, Metal). --play skips the port's menu.
cd "$(dirname "$0")"
mkdir -p work/runs
# RPCS3's firmware on macOS
fw="$HOME/Library/Application Support/rpcs3/dev_flash"
[ -n "${PS3_DEV_FLASH:-}" ] || [ ! -d "$fw" ] || export PS3_DEV_FLASH="$fw"
LOG="work/runs/play-$(date +%Y%m%d-%H%M%S).log"
echo "log: $LOG"
PS3_VERBOSE="${PS3_VERBOSE:-0}" ./work/port/build-vk/MyGameRecomp disc/PS3_GAME/USRDIR/EBOOT.elf "$@" 2>&1 | tee "$LOG"
EOF
        chmod +x "$ROOT/Jogar.command"; LAUNCH="$ROOT/Jogar.command" ;;
    windows)
        cp "$BIN" "$ROOT/MyGameRecomp.exe"
        # The DLLs it imports from MSYS2 (SDL2, libpng, zlib, ...), beside it.
        ldd "$BIN" 2>/dev/null | awk '/\/(ucrt64|mingw64|clang64)\/bin\// {print $3}' | sort -u |
            while read -r dll; do cp "$dll" "$ROOT/"; done
        cp "$ROOT/work/port/windows/play.bat" "$ROOT/Jogar.bat"
        LAUNCH="$ROOT\\Jogar.bat"
        # Jogar.exe starts the game with no console window (the .bat's console takes the focus off the game
        # and raises the touch keyboard on a handheld); Jogar.bat stays as the fallback.
        if gcc -O2 -s -static -mwindows -municode "$ROOT/work/port/windows/launcher.c" -o "$ROOT/Jogar.exe" 2>/dev/null; then
            LAUNCH="$ROOT\\Jogar.exe"
        fi ;;
esac

# The firmware the game reads (/dev_flash): RPCS3's.
fw=""
for d in "${PS3_DEV_FLASH:-}" "$HOME/.var/app/net.rpcs3.RPCS3/config/rpcs3/dev_flash" "$HOME/.config/rpcs3/dev_flash" \
         "$HOME/Library/Application Support/rpcs3/dev_flash" "$ROOT/dev_flash"; do
    [ -n "$d" ] && [ -d "$d" ] && { fw="$d"; break; }
done

say "Done / pronto"
note "play / jogar: $LAUNCH$([ "$COOP" = 1 ] && echo "   (co-op: work/coop-*.sh, docs/coop/MOD_BUILD.md)")"
if [ -z "$fw" ]; then
    note "no PS3 firmware (dev_flash) found: install the official PS3 firmware in RPCS3"
    note "(File > Install Firmware), or put dev_flash/ next to this script, or set PS3_DEV_FLASH."
fi
note "Everything in work/ and the executable come from YOUR disc: keep them to yourself."
