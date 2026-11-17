#!/usr/bin/env bash
# One game start with a community mod in the Mod Manager's format, made here from
# the game's own Cole file and kept in /tmp (nothing of it is committed): a zip
# with an options file (modular.json) and an xpps patch that writes the file's own
# first bytes back, installed by modfmt.cpp's zip install, then enabled in a
# private settings.ini. The game must load the built copy: the archive's TOC hides
# cole_default.xpps, the open is answered with the build, and nothing crashes.
#
# PASS: "[modfmt] built cole_default.xpps", "[fs] mod file: 'cole_default.xpps'",
# the TOC hidden line, the world drawing, no crash report.
# Needs work/port/build-vk (the game) and the toolkit (PS3RECOMP_DIR, for the PSARC reader);
# builds its two small helpers (modfmt_tools/) into /tmp. One game instance (fs_guard keeps it to the cap).
# Usage: tests/modfmt_game.sh [menu]      menu: the F1 menu opens by itself on the Mods tab (PS3_UI_MENU, PS3_UI_TAB),
#                                         which draws the tab and logs "[mods] tab: ..."; the engine shots
#                                         (PS3RECOMP_ENG_SHOT) are of the 3D target and never hold the ImGui menu
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
. "$HERE/lib_fast_start.sh"
ROOT="$(cd "$FS_WORK/.." && pwd)"
SCR=/tmp/modfmt-scratch
mkdir -p "$SCR/mods" "$SCR/user" "$SCR/cache"

# 1. the game's own Cole file, from its archive (read only), and the zip around it
XT="$SCR/xt"
TK="${PS3RECOMP_DIR:-$HOME/tools/ps3recomp-infamous}"
[ -x "$XT" ] || c++ -std=c++20 -I"$TK/runtime/ppu" "$HERE/modfmt_tools/psarc_extract.cpp" -lz -o "$XT" || exit 2
[ -x "$SCR/inst" ] || c++ -std=c++17 -I"$FS_WORK/port" "$HERE/modfmt_tools/zip_install.cpp" "$FS_WORK/port/modfmt.cpp" "$FS_WORK/port/settings.cpp" -lz -o "$SCR/inst" || exit 2
"$XT" "$ROOT/hdd0/game/BCUS98125_INSTALL/USRDIR/cache/psarc/install1/infamous1.psarc_s" cole_default.xpps "$SCR/cole_default.xpps" > /dev/null || exit 2
python3 -I - "$SCR" <<'PY' || exit 2
import struct, sys, zipfile
scr = sys.argv[1]
d = open(scr + '/cole_default.xpps', 'rb').read()
u = lambda o: struct.unpack('>I', d[o:o + 4])[0]
tab, data_off = u(24), u(40)
f0 = tab + 24 + u(tab + 4) * 28
a = data_off + u(f0 + 8)
with zipfile.ZipFile(scr + '/Synthetic Identity.zip', 'w', zipfile.ZIP_DEFLATED) as z:
    z.writestr('Synthetic Identity/mod.json', '{"game":"inf2","name":"Synthetic Identity","author":"test","version":"0.1","description":"writes the game\'s own bytes back"}')
    z.writestr('Synthetic Identity/modular.json', '{"groups":[{"id":"patch","name":"Patch","type":"dropdown","options":[{"id":"head","name":"First 8 bytes","paths":["options/head"]},{"id":"none","name":"Nothing","paths":["options/none"]}]}]}')
    z.writestr('Synthetic Identity/options/head/xpps_patches/cole_default.xpps/file_0_%08x_offset_00000000.bin' % a, d[a:a + 8])
    z.writestr('Synthetic Identity/options/none/readme.txt', 'nothing')
PY
"$SCR/inst" "$SCR/Synthetic Identity.zip" "$SCR/mods" || exit 2
rm -rf "$SCR/cache"/*
printf '[mods]\nenabled = Synthetic Identity\n' > "$SCR/user/settings.ini"

# 2. one game, a private settings folder and mods folder
fs_guard || exit 2
fs_new_run modfmt
fs_env
EXTRA=()
[ "${1:-}" = menu ] && EXTRA=(PS3_UI_MENU=1 PS3_UI_TAB=mods)
fs_launch PS3_USER_DIR="$SCR/user" PS3_MODS_DIR="$SCR/mods" PS3_MODFMT_CACHE="$SCR/cache" "${EXTRA[@]}"
# the world draws: frames of the 3D scene in the 10 s counter
fs_wait 'frames in 10s: [1-9][0-9]* world' 240; rc=$?
sleep 12
fs_stop
echo "--- log lines"
grep -E '\[modfmt\]|\[fs\] mod file|\[mods\]' "$FS_LOG" | head -20
ok=1
grep -q '\[modfmt\] built cole_default.xpps' "$FS_LOG" || ok=0
grep -q "\[fs\] mod file: 'cole_default.xpps'" "$FS_LOG" || ok=0
grep -q '\[modfmt\] .*psarc_s: .*hidden' "$FS_LOG" || ok=0
[ -s "$FS_LOG.crash.txt" ] && ok=0
[ "$rc" = 0 ] || ok=0
[ "${1:-}" = menu ] && { grep -q '\[mods\] tab: 1 mod.*Synthetic Identity (on)' "$FS_LOG" || ok=0; }
echo "modfmt_game: $([ "$ok" = 1 ] && echo PASS || echo FAIL) (log $FS_LOG)"
[ "$ok" = 1 ]
