#!/usr/bin/env bash
# A/B of the temporal upscaler mod (docs/UPSCALERS.md) against the base port's
# present chain, in the game, full screen on the player's monitor, from a COPY
# of the newest save (work/runs/heavy_bench.sh does the loading and the
# timing; this only sets the variants). Each run stands still, then turns the
# camera for TURN_S seconds (the motion the vectors have to follow).
#
#   work/tests/upscale_ab.sh [variant ...]      default: all of them
#
# Variants: base (the player's chain: native, SMAA), fsr1q (FSR 1 + SMAA from
# the quality preset's render size), fsr2n (FSR 2 at 1x, as AA), fsr2q (FSR 2
# quality), fsr2p (FSR 2 performance), mv1 (vector view), mv2 (reprojection
# error view and its numbers in the log), hud (the HUD mask over FSR 2).
# Results: work/runs/upscale_<time>/<variant>/ (game.log, post/*.ppm), and a
# summary of steady fps, frame times and the mod's log lines.
#
# Never alongside a running game (heavy_bench.sh refuses too).
set -u
if pgrep -f "work/[p]lay.sh" >/dev/null || pgrep -x MyGameRecomp >/dev/null; then
    echo "upscale_ab: the game is running, not starting" >&2; exit 2
fi
WORK=/home/th/Documentos/ps3infamou/work
OUT=$WORK/runs/upscale_$(date +%m%d_%H%M%S)
mkdir -p "$OUT"
OUT_H=${OUT_H:-1440}          # the monitor's rows (DP-2, 3440x1440)
VARIANTS=("$@")
[ ${#VARIANTS[@]} -eq 0 ] && VARIANTS=(base fsr1q fsr2n fsr2q fsr2p mv1 mv2 hud)

for v in "${VARIANTS[@]}"; do
    if pgrep -x MyGameRecomp >/dev/null; then echo "upscale_ab: a game started meanwhile, stopping" >&2; break; fi
    mkdir -p "$OUT/$v/post"
    env_v=(PS3RECOMP_VK_WINDOW=1 PS3RECOMP_VK_FULLSCREEN=1 PS3RECOMP_VK_GPUPROF=1
           PS3RECOMP_VK_POST_SHOT="$OUT/$v/post" PS3RECOMP_VK_POST_SHOT_EVERY=${SHOT_EVERY:-900}
           PS3_SKIP_LAUNCHER=1 PS3RECOMP_POST_AA=smaa PS3RECOMP_FPS_LIMIT=0)
    mod=(PS3RECOMP_MOD_UPSCALE=1 PS3RECOMP_TU_LOG=1 PS3RECOMP_TU_OUTPUT_H=$OUT_H)
    case $v in
        base)  ;;
        fsr1q) env_v+=(PS3RECOMP_UPSCALE=fsr1 PS3RECOMP_RES_SCALE_Y=$(python3 -c "print(round($OUT_H/1.5/720*1280)/1280)")) ;;
        fsr2n) env_v+=("${mod[@]}" PS3RECOMP_TU=fsr2 PS3RECOMP_TU_QUALITY=native) ;;
        fsr2q) env_v+=("${mod[@]}" PS3RECOMP_TU=fsr2 PS3RECOMP_TU_QUALITY=quality) ;;
        fsr2p) env_v+=("${mod[@]}" PS3RECOMP_TU=fsr2 PS3RECOMP_TU_QUALITY=performance) ;;
        mv1)   env_v+=("${mod[@]}" PS3RECOMP_TU=none PS3RECOMP_TU_QUALITY=quality PS3RECOMP_VK_MV_DEBUG=1) ;;
        mv2)   env_v+=("${mod[@]}" PS3RECOMP_TU=none PS3RECOMP_TU_QUALITY=quality PS3RECOMP_VK_MV_DEBUG=2) ;;
        hud)   env_v+=("${mod[@]}" PS3RECOMP_TU=fsr2 PS3RECOMP_TU_QUALITY=quality PS3RECOMP_VK_MV_DEBUG=4) ;;
        *) echo "unknown variant $v" >&2; continue ;;
    esac
    echo "== $v: ${env_v[*]}"
    res=$(env "${env_v[@]}" TURN=${TURN:-170} TURN_S=${TURN_S:-8} TMAX=${TMAX:-260} "$WORK/runs/heavy_bench.sh")
    dir=$(printf '%s\n' "$res" | head -1)
    [ -d "$dir" ] && mv "$dir/game.log" "$OUT/$v/" 2>/dev/null
    printf '%s\n' "$res" | tail -2 | tee "$OUT/$v/fps.txt"
    grep -a "\[upscale\]\|\[frametime\]\|vk-gpuprof\|present chain:" "$OUT/$v/game.log" | tail -40 > "$OUT/$v/summary.txt"
    rm -rf "$dir"
done
echo "$OUT"
