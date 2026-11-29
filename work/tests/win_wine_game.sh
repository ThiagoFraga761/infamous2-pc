#!/usr/bin/env bash
# BIN for lib_fast_start.sh's fs_launch: the Windows build under Wine, in its own
# prefix (never ~/.wine). Wine's winevulkan hands Vulkan to the host driver.
HERE="$(cd "$(dirname "$0")" && pwd)"
export WINEPREFIX="${WINEPREFIX:-$HERE/../runs/wineprefix}"
export WINEARCH=win64 WINEDLLOVERRIDES="mscoree,mshtml=" WINEDEBUG="${WINEDEBUG:--all}"
WINBIN="${WINBIN:-$HERE/../port/build-win/dist}"
# the .exe reads the Windows environment: PS3_* paths are Unix paths Wine maps under Z:
exec wine "$WINBIN/MyGameRecomp.exe" "$@"
