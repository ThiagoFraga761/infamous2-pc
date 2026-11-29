#!/usr/bin/env bash
# Temporal stability of the upscaler mod (docs/UPSCALERS.md "Tremor"): the game from the fixed test save,
# standing still, the presented picture (PS3RECOMP_VK_POST_SHOT) every SHOT_EVERY frames, then
# work/tests/upscale_shake.py over the shots. A still camera with the jitter working shows the same
# picture every frame; what changes from shot to shot is the shake (plus the scene's own animation,
# which the jitter=0 variant measures).
#
#   work/tests/upscale_shake.sh <variant> [NAME=value ...]
#
# Variants: fsr2 fsr3 fsr4 (quality preset), fsr4j0 (FSR 4 without jitter), base (the chain, no mod).
# Extra NAME=value go to the game's environment. Results: work/runs/shake_<variant>_<time>_<pid>/.
# Every launch holds /tmp/infamous-run.lock (other agents run the game too).
set -u
. "$(dirname "$0")/lib_fast_start.sh"
v=${1:?variant}; shift
fs_guard || exit 2
fs_new_run "shake_$v"
fs_env
OUT_H=${OUT_H:-720}
MOD=(PS3RECOMP_MOD_UPSCALE=1 PS3RECOMP_TU_LOG=1 PS3RECOMP_TU_OUTPUT_H=$OUT_H PS3RECOMP_TU_QUALITY=${QUALITY:-quality})
case $v in
    base)   args=() ;;
    fsr2)   args=("${MOD[@]}" PS3RECOMP_TU=fsr2) ;;
    fsr3)   args=("${MOD[@]}" PS3RECOMP_TU=fsr3) ;;
    fsr4)   args=("${MOD[@]}" PS3RECOMP_TU=fsr4) ;;
    fsr4j0) args=("${MOD[@]}" PS3RECOMP_TU=fsr4 PS3RECOMP_TU_JITTER=0) ;;
    fsr3j0) args=("${MOD[@]}" PS3RECOMP_TU=fsr3 PS3RECOMP_TU_JITTER=0) ;;
    *) echo "unknown variant $v" >&2; exit 2 ;;
esac
export TMAX=${TMAX:-200}
gate=$FS_OUT/shot.gate
fs_launch "${args[@]}" "$@" PS3RECOMP_VK_POST_SHOT="$FS_OUT/shots" PS3RECOMP_VK_POST_SHOT_EVERY=${SHOT_EVERY:-29} \
    PS3RECOMP_VK_POST_SHOT_GATE="$gate"
fs_wait_world 150 || { echo "no world"; fs_stop; exit 1; }
# Shots only while the gate file exists (the toolkit's PS3RECOMP_VK_POST_SHOT_GATE).
sleep "${SETTLE_S:-20}"; t0=$(date +%s.%N); : > "$gate"; sleep "${STILL_S:-40}"; rm -f "$gate"; t1=$(date +%s.%N)
# optional motion: PAD="RX=160" for PAD_S seconds after the still part, shots from 1 s into it
if [ -n "${PAD:-}" ]; then
    echo "$PAD" > "$FS_PAD1"; sleep 1; t2=$(date +%s.%N); : > "$gate"; sleep "${PAD_S:-4}"; rm -f "$gate"; t3=$(date +%s.%N)
    : > "$FS_PAD1"; sleep 2
fi
fs_stop
grep -a "\[upscale\]" "$FS_LOG" | grep -v "mv debug" | sort | uniq -c | sort -rn | head -20
python3 "$(dirname "$0")/upscale_shake.py" "$FS_OUT/shots" "$t0" "$(echo "$t1 + 3" | bc)" | tee "$FS_OUT/shake.txt"
[ -n "${PAD:-}" ] && python3 "$(dirname "$0")/upscale_shake.py" --motion "$FS_OUT/shots" "$t2" "$(echo "$t3 + 3" | bc)" | tee -a "$FS_OUT/shake.txt"
# The PPMs are 12 MB each at 2560x1600: KEEP_SHOTS=1 keeps them.
[ -n "${KEEP_SHOTS:-}" ] || rm -rf "$FS_OUT/shots"
echo "$FS_OUT"
