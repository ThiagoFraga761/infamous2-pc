#!/usr/bin/env bash
# Two game starts that prove the creator kit end to end (docs/MODDING.md), with a mod made here and kept in /tmp:
#   run 1  dumps textures (PS3RECOMP_TEXPACK_DUMP) to find the hash of a texture the game really draws;
#   run 2  a mod "SdkProbe" (mod.json) with textures/<that hash>.png, a data patch (patches/probe.ini) and a
#          second mod "SdkProbe2" that clashes with it; both enabled in a private settings.ini.
# PASS (run 2 log): "[texpack] loaded <mods>/SdkProbe2/textures/<hash>_clash.png" (the later mod wins the clash), "[modpatch] SdkProbe/..: applied",
# "[modpatch] ... still holds ... after 10 s", "[mods] clash: texture <hash>", the patch REFUSED for a code-segment
# address, the world drawing, no crash report.
# Wrap in the machine's game lock:  flock /tmp/infamous-run.lock work/tests/modsdk_game.sh
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
. "$HERE/lib_fast_start.sh"
SCR=/tmp/modsdk-scratch
rm -rf "$SCR"; mkdir -p "$SCR/mods" "$SCR/user" "$SCR/dump"
grep MemAvailable /proc/meminfo | awk '{ if ($2 < 6000000) { print "modsdk_game: less than 6 GB free, not starting"; exit 1 } }' || exit 2

# ---- run 1: which textures does the game draw?
fs_guard || exit 2
fs_new_run modsdk_dump
fs_env
printf '[mods]\nenabled =\n' > "$SCR/user/settings.ini"
TMAX=300 fs_launch PS3_USER_DIR="$SCR/user" PS3_MODS_DIR="$SCR/mods" PS3RECOMP_TEXPACK_DUMP="$SCR/dump"
fs_wait_world 200; rc1=$?
for _ in $(seq 1 30); do [ "$(ls "$SCR/dump" | wc -l)" -ge 25 ] && break; sleep 1; done
fs_stop
echo "run 1: world rc=$rc1, $(ls "$SCR/dump" | wc -l) textures dumped"
[ "$rc1" = 0 ] || { echo "modsdk_game: FAIL (run 1: the world did not come up)"; exit 1; }
PICK=$(ls -S "$SCR/dump" | sed -n '5p')       # a mid-sized one: not the biggest (slow to decode), not a stub
HASH=${PICK%%_*}
[ -n "$HASH" ] || { echo "modsdk_game: FAIL (no texture dumped)"; exit 1; }
echo "picked $PICK"

# ---- the mods, made with the kit's own tool
MK="python3 $FS_WORK/tools/modkit.py"
$MK new SdkProbe --mods-dir "$SCR/mods" --author test > /dev/null || exit 2
$MK new SdkProbe2 --mods-dir "$SCR/mods" > /dev/null || exit 2
cp "$SCR/dump/$PICK" "$SCR/mods/SdkProbe/textures/$PICK"
cp "$SCR/dump/$PICK" "$SCR/mods/SdkProbe2/textures/${HASH}_clash.png"
# 0xA008A3 is the script global the skip-cutscenes mod sets (rpi/skip-cutscenes/REQUEST.md); skipcut is off in this run
cat > "$SCR/mods/SdkProbe/patches/probe.ini" <<'INI'
[skippable]
name = Cutscenes skippable (probe)
description = the byte the pause menu's PULAR VIDEO entry reads
expect be8 0x00A008A3 = 0
be8 0x00A008A3 = 1
apply = after 3000

[code]
name = Code segment (must be refused)
be32 0x00010000 = 0x60000000
INI
$MK validate SdkProbe --mods-dir "$SCR/mods" | tail -4
printf '[mods]\nenabled = SdkProbe,SdkProbe2\nskipcut = 0\n' > "$SCR/user/settings.ini"

# ---- run 2
fs_guard || exit 2
fs_new_run modsdk
fs_env
TMAX=300 fs_launch PS3_USER_DIR="$SCR/user" PS3_MODS_DIR="$SCR/mods"
fs_wait_world 200; rc=$?
fs_wait "still holds|the game changed" 60
sleep 3
fs_stop
echo "--- log lines"
grep -E '\[mods\]|\[modpatch\]|\[texpack\]' "$FS_LOG" | head -30
ok=1
# SdkProbe2 is later in the list, so its copy of the texture wins and SdkProbe's is shadowed
grep -q "\[texpack\] loaded .*SdkProbe2/textures/${HASH}_clash.png" "$FS_LOG" || ok=0
grep -q "SdkProbe/textures .*already taken by an earlier folder" "$FS_LOG" || ok=0
grep -q '\[modpatch\] SdkProbe/skippable: applied' "$FS_LOG" || ok=0
grep -q '\[modpatch\] SdkProbe/skippable: still holds be8 0x00A008A3' "$FS_LOG" || ok=0
grep -q '\[modpatch\] SdkProbe/code: REFUSED' "$FS_LOG" || ok=0
grep -q "\[mods\] clash: texture $HASH" "$FS_LOG" || ok=0
[ -s "$FS_LOG.crash.txt" ] && ok=0
[ "$rc" = 0 ] || ok=0
echo "modsdk_game: $([ "$ok" = 1 ] && echo PASS || echo FAIL) (log $FS_LOG)"
[ "$ok" = 1 ]
