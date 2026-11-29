#!/usr/bin/env bash
# The upscaler in motion at the game's real frame rate: the game full screen from the fixed test save,
# Cole walking forward while the camera turns slowly (PAD), and the monitor recorded with wf-recorder
# for REC_S seconds (no readback in the game, so the frame rate is the player's). The video lands in
# the run directory; work/tests/upscale_motion_frames.py takes frames out of it.
#
#   work/tests/upscale_motion_rec.sh <variant> [NAME=value ...]     variants as upscale_shake.sh
#
# OUTPUT=<connector> (DP-2) is the monitor the game opens on (settings.ini display_name).
# Every launch holds /tmp/infamous-run.lock (other agents run the game too).
set -u
. "$(dirname "$0")/lib_fast_start.sh"
v=${1:?variant}; shift
fs_guard || exit 2
fs_new_run "motion_$v"
fs_env
OUT_H=${OUT_H:-1440}
MOD=(PS3RECOMP_MOD_UPSCALE=1 PS3RECOMP_TU_LOG=1 PS3RECOMP_TU_OUTPUT_H=$OUT_H PS3RECOMP_TU_QUALITY=${QUALITY:-balanced})
case $v in
    base)   args=() ;;
    fsr2)   args=("${MOD[@]}" PS3RECOMP_TU=fsr2) ;;
    fsr3)   args=("${MOD[@]}" PS3RECOMP_TU=fsr3) ;;
    fsr4)   args=("${MOD[@]}" PS3RECOMP_TU=fsr4) ;;
    fsr4j0) args=("${MOD[@]}" PS3RECOMP_TU=fsr4 PS3RECOMP_TU_JITTER=0) ;;
    *) echo "unknown variant $v" >&2; exit 2 ;;
esac
export TMAX=${TMAX:-150}
fs_launch "${args[@]}" PS3RECOMP_VK_FULLSCREEN=1 "$@"
fs_wait_world 150 || { echo "no world"; fs_stop; exit 1; }
sleep "${SETTLE_S:-20}"
echo "${PAD:-LY=40 RX=165}" > "$FS_PAD1"
sleep 1
timeout -s INT "${REC_S:-4}" wf-recorder -y -o "${OUTPUT:-DP-2}" -c libx264 -p crf=10 -p preset=ultrafast -f "$FS_OUT/motion.mkv" \
    > "$FS_OUT/rec.log" 2>&1
: > "$FS_PAD1"
sleep 1
fs_stop
grep -a "rsx fps\] [0-9]" "$FS_LOG" | tail -2
echo "$FS_OUT"
