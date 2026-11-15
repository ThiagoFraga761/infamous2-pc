#!/usr/bin/env bash
# A/B of the temporal upscaler mod (docs/UPSCALERS.md) against the base port's
# present chain, in the game, full screen, from a COPY of the newest save
# (continue, stand still, then turn the camera for TURN_S seconds at TURN_AT:
# the motion the vectors have to follow).
#
#   work/tests/upscale_ab.sh [variant ...]      default: all of them
#
# Variants: base (the player's chain, SMAA), fsr1q (FSR 1 + SMAA from the
# quality preset's render size), fsr2n (FSR 2 at 1x, as AA), fsr2q (FSR 2
# quality), fsr2p (FSR 2 performance), fsr3n/fsr3q/fsr3p (FSR 3.1), fsr4 (falls back), mv1 (vector view), mv2 (reprojection
# error view and its numbers in the log), hud (the HUD mask over FSR 2).
# Results: work/runs/upscale_<time>/<variant>/ (game.log, post/*.ppm, fps.txt).
#
# Sharing the machine: never with the player's game (work/play.sh); at most
# two game instances (one per agent: run variants one after another); the frame-rate variants hold /tmp/infamous-perf.lock
# exclusively, the debug views (mv1, mv2, hud) shared.
set -u
WORK=/home/th/Documentos/ps3infamou/work
SRC=${SRC:-$( [ -d /home/th/Documentos/ps3infamou/work/runs/test_save ] && echo /home/th/Documentos/ps3infamou/work/runs/test_save || echo /home/th/Documentos/ps3infamou/gamedata/dev_hdd0/home/00000001/savedata)}
OUT=$WORK/runs/upscale_$(date +%m%d_%H%M%S)_$$
mkdir -p "$OUT"
OUT_H=${OUT_H:-1440}          # the window's rows the quality preset divides
TMAX=${TMAX:-230}; TURN=${TURN:-230}; TURN_AT=${TURN_AT:-130}; TURN_S=${TURN_S:-12}
VARIANTS=("$@")
[ ${#VARIANTS[@]} -eq 0 ] && VARIANTS=(base fsr1q fsr2n fsr2q fsr2p mv1 mv2 hud)

wait_slot() {
    # ...and a machine quiet enough that the game reaches the world in time.
    while pgrep -f "work/[p]lay.sh" >/dev/null || [ "$(pgrep -x MyGameRecomp | wc -l)" -ge 2 ] ||
          [ "$(awk '{print int($1)}' /proc/loadavg)" -ge "${MAX_LOAD:-9}" ]; do sleep 5; done
}

run_one() {   # variant, then NAME=value...
    local v=$1; shift
    local d=$OUT/$v; mkdir -p "$d/post" "$d/save"
    cp -a "$SRC/." "$d/save/"
    local pf=$d/pad.txt; : > "$pf"
    ( cd "$WORK/.." && env PS3_SAVEDATA_ROOT="$d/save" PS3_SYS_LANG=pt PS3_VERBOSE=0 SDL_NO_SIGNAL_HANDLERS=1 \
        SDL_AUDIODRIVER=dummy PS3RECOMP_VK_GUEST_PROGRAMS=1 PS3RECOMP_ENG_FPSLOG=1 PS3RECOMP_FTLOG=1 \
        PS3_PAD_FILE="$pf" PAD_SCRIPT="45:0x4000,55:0x4000,65:0x4000,75:0x4000,85:0x4000" \
        PS3RECOMP_VK_WINDOW=1 PS3RECOMP_VK_FULLSCREEN=1 PS3RECOMP_VK_GPUPROF=1 PS3_SKIP_LAUNCHER=1 \
        PS3RECOMP_VK_POST_SHOT="$d/post" PS3RECOMP_VK_POST_SHOT_EVERY=${SHOT_EVERY:-900} \
        PS3RECOMP_POST_AA=smaa PS3RECOMP_FPS_LIMIT=0 "$@" \
        timeout -k 5 "$TMAX" "$WORK/port/build-vk/MyGameRecomp" disc/PS3_GAME/USRDIR/EBOOT.elf > "$d/game.log" 2>&1 ) &
    local tp=$!
    # PAD="LY=0" (any pad-file line, e.g. run forward) for PAD_S seconds at
    # TURN_AT instead of the camera turn.
    ( sleep "$TURN_AT"; echo "${PAD:-RX=$TURN}" > "$pf"; sleep "${PAD_S:-$TURN_S}"; : > "$pf" ) &
    wait $tp
    grep -a "rsx fps\] [0-9]" "$d/game.log" | awk '{printf "%s ", int($3)} END {print ""}' > "$d/fps.txt"
    grep -a "rsx fps\] [0-9]" "$d/game.log" | awk 'NR>=12 {s+=$3;n++} END {if (n) printf "steady %.1f\n", s/n}' >> "$d/fps.txt"
    rm -rf "$d/save"
    echo "== $v: $(tail -1 "$d/fps.txt")"
}

MOD=(PS3RECOMP_MOD_UPSCALE=1 PS3RECOMP_TU_LOG=1 PS3RECOMP_TU_OUTPUT_H=$OUT_H)
for v in "${VARIANTS[@]}"; do
    case $v in
        base)  args=() ;;
        fsr1q) args=(PS3RECOMP_UPSCALE=fsr1 PS3RECOMP_RES_SCALE_Y=$(python3 -c "print(round($OUT_H/1.5/720*1280)/1280)")) ;;
        fsr2n) args=("${MOD[@]}" PS3RECOMP_TU=fsr2 PS3RECOMP_TU_QUALITY=native) ;;
        fsr2q) args=("${MOD[@]}" PS3RECOMP_TU=fsr2 PS3RECOMP_TU_QUALITY=quality) ;;
        fsr2p) args=("${MOD[@]}" PS3RECOMP_TU=fsr2 PS3RECOMP_TU_QUALITY=performance) ;;
        mv1)   args=("${MOD[@]}" PS3RECOMP_TU=none PS3RECOMP_TU_QUALITY=quality PS3RECOMP_VK_MV_DEBUG=1) ;;
        mv2)   args=("${MOD[@]}" PS3RECOMP_TU=none PS3RECOMP_TU_QUALITY=quality PS3RECOMP_VK_MV_DEBUG=2) ;;
        mv3)   args=("${MOD[@]}" PS3RECOMP_TU=none PS3RECOMP_TU_QUALITY=quality PS3RECOMP_VK_MV_DEBUG=3) ;;
        fsr3n) args=("${MOD[@]}" PS3RECOMP_TU=fsr3 PS3RECOMP_TU_QUALITY=native) ;;
        fsr3q) args=("${MOD[@]}" PS3RECOMP_TU=fsr3 PS3RECOMP_TU_QUALITY=quality) ;;
        fsr3p) args=("${MOD[@]}" PS3RECOMP_TU=fsr3 PS3RECOMP_TU_QUALITY=performance) ;;
        fsr4)  args=("${MOD[@]}" PS3RECOMP_TU=fsr4 PS3RECOMP_TU_QUALITY=quality) ;;
        hud)   args=("${MOD[@]}" PS3RECOMP_TU=fsr2 PS3RECOMP_TU_QUALITY=quality PS3RECOMP_VK_MV_DEBUG=4) ;;
        *) echo "unknown variant $v" >&2; continue ;;
    esac
    case $v in mv1|mv2|mv3|hud) mode=-s ;; *) mode=-x ;; esac
    [ -n "${LOCK_MODE:-}" ] && mode=$LOCK_MODE   # -s: a picture comparison, not a frame-rate number
    wait_slot
    # flock re-enters this script for one variant; EXTRA_ENV adds variables to every run.
    export -f run_one wait_slot; export OUT WORK SRC TMAX TURN TURN_AT TURN_S SHOT_EVERY PAD PAD_S
    flock $mode /tmp/infamous-perf.lock bash -c 'wait_slot; run_one "$@"' _ "$v" "${args[@]}" ${EXTRA_ENV:-}
done
echo "$OUT"
