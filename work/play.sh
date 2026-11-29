#!/usr/bin/env bash
# Play the inFAMOUS 2 port in a window, with the game's own shaders on Vulkan.
#
#   work/play.sh            window + controller (SDL GameController) + sound
#   work/play.sh --play     without the port's start screen
#   work/play.sh --title    straight to the game's own title screen ("Começar
#                           um jogo novo"), the saves backed up first
#   work/play.sh --dump N   also keep every N-th frame as work/runs/play/f_*.ppm
#
# A controller must be connected before launch (SDL picks it up at start).
# Close the window to quit.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(dirname "$HERE")"
BIN="$HERE/port/build-vk/MyGameRecomp"
[ -x "$BIN" ] || { echo "missing $BIN -- build work/port/build-vk first" >&2; exit 1; }

export PS3RECOMP_VK_GUEST_PROGRAMS=1
# On by default in the port: the GPU does the ambient occlusion and the
# lighting the SPU jobs did. PS3RECOMP_NATIVE_SSAO=0 / PS3RECOMP_NATIVE_LIGHTING=0
# turn either off; =2 compares the GPU's result with the SPU's (a diagnostic).
export PS3RECOMP_VK_WINDOW=1
# Mailbox presentation by default: no tearing, no wait on the display, and no
# stall while the window is hidden. PS3RECOMP_VK_PRESENT=fifo is vsync.
# PS3RECOMP_RES_SCALE=2 (or 3) renders at that multiple of 1280x720.
# PS3RECOMP_VK_FULLSCREEN=1 opens the window fullscreen.
export SDL_NO_SIGNAL_HANDLERS=1
# The FPS limit comes from user/settings.ini (60 by default: the uncapped game
# swings between ~110 and ~35 fps in the city, and a steady 60 felt better and
# halved the worst frames), so the in-game menu (F1) can change it.
# PS3RECOMP_FPS_LIMIT=<n> (0 = none) still overrides it for one run.
# Drivers keep compiled shaders in one disk cache shared by every program,
# capped at 1 GB and full on this desktop, so a driver update or another game
# evicted this title's pipelines: seconds-long first frames. A cache of its own.
export MESA_SHADER_CACHE_DIR="${MESA_SHADER_CACHE_DIR:-$HOME/.cache/ps3recomp/mesa}"
export MESA_SHADER_CACHE_MAX_SIZE="${MESA_SHADER_CACHE_MAX_SIZE:-4G}"
# Every 10 s, "[rsx fps] N fps ..." in this terminal.
export PS3RECOMP_ENG_FPSLOG=1
export PS3RECOMP_FTLOG=1
GAME_ARGS=()
while [ $# -gt 0 ]; do
    case "$1" in
        --dump)
            mkdir -p "$HERE/runs/play"
            export PS3RECOMP_VK_DUMP="$HERE/runs/play/f"
            shift
            case "${1:-}" in
                [0-9]*) export PS3RECOMP_VK_DUMP_EVERY="$1"; shift ;;
                *)      export PS3RECOMP_VK_DUMP_EVERY=300 ;;
            esac ;;
        --play|--title) GAME_ARGS+=("$1"); shift ;;
        *) echo "play.sh: unknown option $1" >&2; exit 2 ;;
    esac
done
# Each run's output also goes to work/runs/play-<time>.log, and any SPU job
# binary the port has no lift for to work/runs/spujob-miss/ -- both local and
# never committed: what a crash report needs.
mkdir -p "$HERE/runs/spujob-miss" "$HERE/runs/spujob-stuck"
export SPU_DUMP_MISS="${SPU_DUMP_MISS:-$HERE/runs/spujob-miss}"
# A job that gets stuck (past its step budget) leaves its staged local store
# here, for PS3RECOMP_SPU_REPLAY=<file> work/port/build-vk/MyGameRecomp.
export SPU_DUMP_STUCK="${SPU_DUMP_STUCK:-$HERE/runs/spujob-stuck}"
# SPURS_JC_TIMING=1: every 200 laps of a job chain, how long a lap runs and how
# long it waits at its guard. Off by default: it times every lap on the hot path.
# The tee below makes stderr a pipe, and with stderr not a terminal the
# runtime logs every SPU job and wait (thousands of lines a second, through
# one lock): quiet unless asked for.
export PS3_VERBOSE="${PS3_VERBOSE:-0}"
# Resolution, VSync, full screen, voices and text, the FPS limit and the
# Vulkan recording thread come from user/settings.ini (work/port/settings.h),
# which the launcher and the in-game menu (F1) write; the defaults are 720p,
# Brazilian Portuguese voices and text, the recording thread on. A variable
# set here or in the shell still wins (PS3_SYS_LANG=en, PS3RECOMP_RES_SCALE=2,
# PS3_VOICE_LANG=english, PS3RECOMP_BE_THREAD=0, ...).
LOG="$HERE/runs/play-$(date +%Y%m%d-%H%M%S).log"
echo "log: $LOG"
# A stall of a few seconds, the kind a player calls a freeze and that is over
# before the watcher below acts: the game itself writes every thread's stack
# into <log>-stalls/ when no frame comes for PS3_STALL_MS (main.cpp).
# PS3_POLLTOP=10 names the main thread's usleep poll sites every 10 s (a freeze
# that spins on a flag shows its guest address). Off by default: it counts on
# the hot path, ~400k polls a second.
export PS3_STALL_MS="${PS3_STALL_MS:-2500}"
export PS3_STALL_DIR="${PS3_STALL_DIR:-${LOG%.log}-stalls}"
mkdir -p "$PS3_STALL_DIR"
# With each stall, the runtime's own state too (fences, job guards and chains,
# SPURS workloads, event queues and flags, dropped signals), as the stall is
# seen and again 15 s in, plus the end of this log and a link to the stacks:
# into work/runs/freezes/<log name>/, made only when a stall comes. Keep that
# folder out of any clean-up; it is the evidence. PS3_FREEZE_DUMP=0 turns the
# state off. SPURS_JC_RING=1 adds the job chains' last 2048 steps to it (off
# here until an A/B on bench_pier.sh shows it costs nothing).
export PS3_FREEZE_DIR="${PS3_FREEZE_DIR:-$HERE/runs/freezes/$(basename "${LOG%.log}")}"
export PS3_FREEZE_LOG="${PS3_FREEZE_LOG:-$LOG}"
# A hang leaves the thread stacks behind: when no "[rsx fps]" line has come
# for 15 s, eu-stack (elfutils) writes every thread's stack -- lifted guest
# functions included, as func_<address> -- next to the log, once.
# A slow stretch leaves a profile behind: after three fps lines in a row under
# PLAY_PROFILE_BELOW (70), counting only windows that are mostly 3D frames
# (not the videos and menus), `perf record` samples the game for 20 s into
# <log>.perf-<time>.data -- at most three a session, two minutes apart.
# PLAY_PROFILE=0 turns it off; PERF=<binary> when perf is not on PATH.
PERF="${PERF:-$(command -v perf || true)}" PERF_LIBS="${LD_LIBRARY_PATH:-}"
if [ -z "$PERF" ] && [ -x "$HOME/tools/perf-rpm/root/usr/bin/perf" ]; then   # unpacked from the rpm
    PERF="$HOME/tools/perf-rpm/root/usr/bin/perf"
    PERF_LIBS="$HOME/tools/perf-rpm/root/usr/lib64${PERF_LIBS:+:$PERF_LIBS}"
fi
# Under an FPS limit the game never gets above it, so "slow" is 5 under it.
fps_cap="${PS3RECOMP_FPS_LIMIT:-$(sed -n 's/^fps_limit *= *\([0-9]*\).*/\1/p' "$ROOT/user/settings.ini" 2>/dev/null | head -1)}"
fps_cap="${fps_cap:-60}"
# Every frame longer than PS3RECOMP_VK_HITCH ms leaves a "[vk hitch]" line:
# pipeline builds, GPU waits, texture and target creation, what the walker,
# the recording thread and the main PPU thread waited on (its longest lv2
# call too), each thread's CPU time, run-queue wait and page faults. The
# session of 07/11 had 90-125 ms frames and nothing in the log to say why.
# Two frames at the limit by default (33 ms at 60, 25 ms at 120 or with no
# limit); it costs a clock read per hook and ~6 us per present.
# PS3RECOMP_VK_HITCH_SCHED=0 keeps the line but drops the /proc sampling.
# Off unless PLAY_HITCH=1 (or PS3RECOMP_VK_HITCH set): with it and the sched
# watch it turns on, the city ran at a median 99 fps against 152 without
# (26/11, autoplay A/B). PLAY_HITCH=1 when a hitch needs explaining.
if [ -z "${PS3RECOMP_VK_HITCH:-}" ] && [ "${PLAY_HITCH:-0}" = 1 ]; then
    hitch_ms=25
    if [ "$fps_cap" -gt 0 ] 2>/dev/null && [ $((2000 / fps_cap)) -gt 25 ]; then
        hitch_ms=$((2000 / fps_cap))
    fi
    export PS3RECOMP_VK_HITCH=$hitch_ms
fi
if [ -z "${PLAY_PROFILE_BELOW:-}" ]; then
    PLAY_PROFILE_BELOW=70
    if [ "$fps_cap" -gt 0 ] 2>/dev/null && [ $((fps_cap - 5)) -lt 70 ]; then PLAY_PROFILE_BELOW=$((fps_cap - 5)); fi
fi
watch_stall() {
    set +e                             # a failing probe must not end the watcher
    local gpid="" off=0 same=0 seen=0 size chunk fps slow=0 profiles=0 last_prof=0
    for _ in $(seq 1 100); do
        gpid=$(pgrep -P $$ -x MyGameRecomp | head -1); [ -n "$gpid" ] && break; sleep 0.2
    done
    [ -n "$gpid" ] || return 0
    # Each thread's CPU share every 10 s, beside the fps in the log, into
    # <log>.threads.txt: which one ran out when the frame rate dropped.
    local tick=0 prev="" cur
    snap() { for t in /proc/"$gpid"/task/*; do
                 local st; st=$(sed 's/.*) //' "$t/stat" 2>/dev/null) || continue
                 set -- $st
                 # The main PPU thread apart from the game's other PPU threads,
                 # which share its name.
                 if [ "${t##*/}" = "$gpid" ]; then echo "main $(( ${12} + ${13} ))"
                 else echo "$(tr ' ' _ < "$t/comm" 2>/dev/null) $(( ${12} + ${13} ))"; fi
             done | awk '{a[$1] += $2} END {for (k in a) print k, a[k]}' | sort; }
    while kill -0 "$gpid" 2>/dev/null; do
        sleep 5
        tick=$((tick + 1))
        if [ $((tick % 2)) = 0 ]; then
            cur=$(snap)
            [ -n "$prev" ] && join <(echo "$prev") <(echo "$cur") |
                awk -v t="$(date +%T)" '{d = $3 - $2; if (d > 100) printf "%s=%d%% ", $1, d / 10} END {printf " %s\n", t}' \
                >> "${LOG%.log}.threads.txt"
            prev=$cur
        fi
        # Only what was logged since the last look.
        size=$(stat -c %s "$LOG" 2>/dev/null || echo 0)
        if [ "$size" -lt "$off" ]; then off=0; fi
        new=$(tail -c +$((off + 1)) "$LOG" 2>/dev/null | head -c $((size - off)))
        chunk=$(printf '%s\n' "$new" | grep -a "rsx fps\] [0-9]")
        # The start screen and a restart for new settings show no game: a
        # freeze counts only once the game has drawn a 3D frame since then.
        printf '%s\n' "$new" | grep -aq "\[ui\] starting again" && seen=0
        if [ -n "$chunk" ]; then
            same=0
            echo "$chunk" | awk '{ if ($9 + 0 > 0) w = 1 } END { exit !w }' && seen=1
            # "[rsx fps] F fps (N frames in 10s: W world, L light)": F, or 999 when W < 80% of N.
            for fps in $(echo "$chunk" | awk '{w = $9 + 0; n = substr($5, 2) + 0; print (n && w * 5 >= n * 4) ? int($3) : 999}'); do
                if [ "$fps" -lt "${PLAY_PROFILE_BELOW:-70}" ]; then slow=$((slow + 1)); else slow=0; fi
            done
        elif [ "$seen" = 1 ]; then
            same=$((same + 5))
        fi
        off=$size
        if [ "${PLAY_PROFILE:-1}" != 0 ] && [ -n "$PERF" ] && [ "$slow" -ge 3 ] && [ "$profiles" -lt 3 ] &&
           [ $(( $(date +%s) - last_prof )) -ge 120 ]; then
            local prof="${LOG%.log}.perf-$(date +%H%M%S).data"
            # Reported right away: a rebuild of the binary later leaves the
            # samples without symbols.
            ( LD_LIBRARY_PATH="$PERF_LIBS" "$PERF" record -q -F 499 -p "$gpid" -o "$prof" -- sleep 20 > /dev/null 2>&1
              LD_LIBRARY_PATH="$PERF_LIBS" "$PERF" report -i "$prof" --no-children --sort comm,sym --stdio \
                  2> /dev/null | grep "%" | head -200 > "${prof%.data}.txt" ) &
            profiles=$((profiles + 1)); last_prof=$(date +%s); slow=0
            echo "[play.sh] fps under ${PLAY_PROFILE_BELOW:-70} for 30 s -- profiling 20 s into $prof" >&2
        fi
        # A freeze: no frame for ~15 s (the fps line comes every 10 s). Every
        # thread's stack, then a 5 s profile of what still runs, and the stacks
        # again 30 s later -- a player closes a frozen game soon.
        if { [ "$same" -eq 15 ] || [ "$same" -eq 45 ]; } && kill -0 "$gpid" 2>/dev/null; then
            local tag; tag=$(date +%H%M%S)
            if command -v eu-stack > /dev/null; then
                eu-stack -p "$gpid" -n 40 > "${LOG%.log}.stall-$tag.stacks" 2>&1
            fi
            if [ "$same" -eq 15 ] && [ -n "$PERF" ]; then
                LD_LIBRARY_PATH="$PERF_LIBS" "$PERF" record -q -F 999 -p "$gpid" \
                    -o "${LOG%.log}.stall-$tag.perf.data" -- sleep 5 > /dev/null 2>&1 &
            fi
            echo "[play.sh] no frame for $same s -- thread stacks in ${LOG%.log}.stall-$tag.stacks" >&2
        fi
    done
}
watch_stall &
WATCH=$!
cd "$ROOT"
# The game in a cgroup scope of its own with 10x the CPU weight of an
# ordinary app: run from a terminal it shared the terminal's scope (weight
# 100), and one busy program elsewhere could keep the RSX thread off its core
# for 176 ms (2026-11-07, "runq rsx=175.7" in the hitch line). systemd-run
# execs the game in place, so it stays this script's child under its own name.
# PLAY_CPU_WEIGHT=0 runs it as before.
LAUNCH=()
if [ "${PLAY_CPU_WEIGHT:-1000}" != 0 ] && command -v systemd-run > /dev/null &&
   systemd-run --user --scope -q true 2> /dev/null; then
    LAUNCH=(systemd-run --user --scope -q -p "CPUWeight=${PLAY_CPU_WEIGHT:-1000}")
fi
${LAUNCH[@]+"${LAUNCH[@]}"} "$BIN" disc/PS3_GAME/USRDIR/EBOOT.elf ${GAME_ARGS[@]+"${GAME_ARGS[@]}"} 2>&1 | tee "$LOG"
kill "$WATCH" 2>/dev/null || true
