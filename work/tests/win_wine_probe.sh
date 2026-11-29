#!/usr/bin/env bash
# The Windows build under Wine (real Vulkan) against the native Linux build, same
# fixed save copy, same scripted pad, same spot. One game instance.
#
#   PLAT=win|linux  MODE=solo|coop  DURATION=60  work/tests/win_wine_probe.sh
#
# Output: work/runs/<plat>_<mode>_*/ with game.log, shots/ (PS3RECOMP_ENG_SHOT),
# save/ (the copy the game wrote to) and a summary line of the [rsx fps] numbers.
# Wine: its own prefix work/runs/wineprefix, stopped by `wineserver -k` on that prefix only.
set -u
. "$(dirname "$(readlink -f "$0")")/lib_fast_start.sh"
PLAT=${PLAT:-win}; MODE=${MODE:-solo}; DURATION=${DURATION:-60}
fs_guard || exit 2
# QUIET=1: start only when no other game instance is running (fps numbers are meaningless beside one)
if [ "${QUIET:-0}" = 1 ]; then
    q=0; while [ "$q" -lt 15 ]; do
        if ps -eo comm= | grep -q '^MyGameRecomp'; then q=0; else q=$((q + 1)); fi; sleep 1
    done 2>/dev/null
    : "waited for a quiet machine"
fi
fs_new_run "${PLAT}_${MODE}"
fs_env
export PS3_SKIP_LAUNCHER=1
SHOTEVERY=${SHOT_EVERY:-400}
env_extra=(PS3RECOMP_ENG_SHOT="$FS_OUT/shots" PS3RECOMP_ENG_SHOT_EVERY="$SHOTEVERY")
[ "$MODE" = coop ] && env_extra+=(PS3RECOMP_COOP_MODE=stream PS3RECOMP_COOP_VIEW2=1 PS3RECOMP_COOP_SPLIT=1)
if [ "$PLAT" = win ]; then
    export BIN="$FS_WORK/tests/win_wine_game.sh"
    export WINEPREFIX="$FS_WORK/runs/wineprefix"
    export PS3_DEV_FLASH="${PS3_DEV_FLASH:-Z:/home/th/.var/app/net.rpcs3.RPCS3/config/rpcs3/dev_flash}"
    export WINEDEBUG=-all
fi
fs_launch "${env_extra[@]}"
fs_stop_mine() {
    for c in $(pgrep -P "$FS_PID"); do kill "$c" 2>/dev/null; done; kill "$FS_PID" 2>/dev/null; wait "$FS_PID" 2>/dev/null
    [ "$PLAT" = win ] && WINEPREFIX="$WINEPREFIX" wineserver -k 2>/dev/null
    sleep 1; kill "$FS_MARKS_PID" 2>/dev/null; fs_report
}
press() { echo "$2" > "$1"; sleep "${3:-0.3}"; : > "$1"; }
# solo: the hero log line is the co-op mod's; the world frames are enough
{ if [ "$MODE" = coop ]; then fs_wait_world 240; else fs_wait 'frames in 10s: [1-9][0-9]* world' 240; fi; } || { echo "world not reached: $(tr '\n' ' ' < "$FS_MARKS")"; tail -5 "$FS_LOG"; fs_stop_mine; exit 1; }
echo "world after $(echo "$(fs_now) - $FS_T0" | bc | cut -d. -f1) s | $(tr '\n' ' ' < "$FS_MARKS")"
if [ "$MODE" = coop ]; then fs_wait 'view2: start' 120; fs_wait 'split: frames/5s|split: on' 40; fi
sleep 5
T=$(date +%s); mark=$(grep -c "rsx fps" "$FS_LOG")
# scripted pad: forward 6 s, jump, forward 6 s, jump, stop 2 s; repeated for DURATION s
while [ $(( $(date +%s) - T )) -lt "$DURATION" ]; do
    echo "LY=0" > "$FS_PAD1"; sleep 6; press "$FS_PAD1" CROSS 0.3
    echo "LY=0" > "$FS_PAD1"; sleep 6; press "$FS_PAD1" CROSS 0.3; sleep 2
    kill -0 "$FS_PID" 2>/dev/null || break
done
: > "$FS_PAD1"; sleep 2
echo "alive: $(kill -0 "$FS_PID" 2>/dev/null && echo yes || echo NO)"
grep "rsx fps" "$FS_LOG" | tail -n +"$((mark + 1))" > "$FS_OUT/fps.txt"
echo "fps lines: $(wc -l < "$FS_OUT/fps.txt")"; cat "$FS_OUT/fps.txt" | cut -c1-140
echo "shots: $(ls "$FS_OUT/shots" 2>/dev/null | wc -l)  save changed: $(diff -rq "$FS_SAVE_SRC" "$FS_OUT/save" 2>&1 | wc -l) files"
fs_stop_mine
echo "out: $FS_OUT"
