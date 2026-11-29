#!/usr/bin/env bash
# The Skins page on a copy of the test save (rpi/skins-anytime, docs/coop/SKINS_ANYTIME.md): skins_all lifts the unlock
# check in RAM, a change goes through the game's own reload, and the save is not asked to say the skins are unlocked.
#
#   tests/skins_anytime.sh change [skin]   the F1 menu opens on the Skins tab, asks for <skin> (default kessler) after a few
#                                          seconds, then one autosave is asked and the unlock flags are logged around it
#   tests/skins_anytime.sh batch           the tab takes a picture of every skin (PS3_UI_SKIN_BATCH); pictures end in
#                                          $FS_OUT/user/skin_previews/
#   tests/skins_anytime.sh pause [skin]    no menu: the game's own pause menu is opened (START on P1's pad), the request is made while it
#                                          is open: it must wait ("waits (the player does not hold the hero") and go once it closes
#   tests/skins_anytime.sh off [skin]      skins_all = 0: the game's own refusal for a skin the save does not have
# Everything lives under work/runs/skins_<mode>_*: own save copy, own user/ folder (settings and previews), the log.
# One game instance (fs_guard keeps it to the cap); never beside the player's game.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
. "$HERE/lib_fast_start.sh"
MODE=${1:-change}; SKIN=${2:-kessler}
fs_guard || exit 2
fs_new_run "skins_$MODE"
fs_env
mkdir -p "$FS_OUT/user" "$FS_OUT/save_before"
cp -a "$FS_OUT/save/." "$FS_OUT/save_before/"
printf '[coop]\nskins_all = %s\n' "$([ "$MODE" = off ] && echo 0 || echo 1)" > "$FS_OUT/user/settings.ini"
EXTRA=(PS3_USER_DIR="$FS_OUT/user" PS3_UI_MENU=1 PS3_UI_TAB=skins PS3RECOMP_COOP_SKIN_TEST_SAVE=1)
case "$MODE" in
    pause)      EXTRA=(PS3_USER_DIR="$FS_OUT/user" PS3RECOMP_COOP_SKIN_TEST_REQ="$SKIN" PS3RECOMP_COOP_SKIN_TEST_REQ_FILE="$FS_OUT/req") ;;
    change|off) EXTRA+=(PS3_UI_SKIN_SEL="$SKIN" PS3_UI_SKIN_AUTO=1) ;;
    batch)      EXTRA+=(PS3_UI_SKIN_BATCH=1) ;;
esac
TMAX=${TMAX:-420}
fs_launch "${EXTRA[@]}"
fs_wait_world 240 || { echo "skins: no world"; fs_stop; exit 1; }
case "$MODE" in
    pause)
        sleep "${PAUSE_AT:-4}"; echo START > "$FS_PAD1"; sleep 0.4; : > "$FS_PAD1"; echo "pause: START pressed"; sleep 2; : > "$FS_OUT/req"
        fs_wait 'waits \(the player does not hold' 60 && echo "pause: the request waits"
        sleep 4; echo START > "$FS_PAD1"; sleep 0.4; : > "$FS_PAD1"; echo "pause: START again"
        fs_wait 'menu: P1 wears' 60 && echo "pause: applied after the pause closed"; sleep 3 ;;
    change)  fs_wait 'skin\] flags 8 s after the autosave' 120 ;;
    off)     fs_wait 'is locked in this save|menu: P1 wears|not in the skin table' 90; sleep 5 ;;
    batch)   fs_wait 'skin pictures: atlas|Prévias prontas|batch of' 200; fs_wait '\[ui\] skin picture: .* (saved|failed|stayed)' 200; sleep "${BATCH_WAIT:-100}" ;;
esac
[ -n "${SHOT_AT:-}" ] && { sleep "$SHOT_AT"; grim "$FS_OUT/screen.png" 2>/dev/null; }
fs_stop
echo "--- log lines"
grep -E '\[coop skin\]|\[skin status\]|\[ui\] skin|\[coop\] CHero ctor' "$FS_LOG" | head -60
echo "--- save diff (before vs after)"
diff -rq "$FS_OUT/save_before" "$FS_OUT/save" || true
echo "run: $FS_OUT"
