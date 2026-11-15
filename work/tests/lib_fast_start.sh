# Fast start for live game tests (docs/TESTING.md). Source it from a test script:
#
#   . "$(dirname "$0")/lib_fast_start.sh"
#   fs_guard                                   # not beside the player's game; at most 2 games on the machine
#   fs_new_run mytest                          # $FS_OUT (own dir), own save copy in $FS_OUT/save, $FS_LOG
#   fs_env                                     # the test env (exported): straight into the save, short co-op waits
#   fs_launch [extra env assignments...]       # starts the game in the background ($FS_PID = the timeout wrapper)
#   fs_wait_world 120 || exit 1                # the hero exists and the world draws
#   fs_wait 'view2: start' 60 || exit 1        # any log line, by regex
#   ...steps...
#   fs_stop                                    # ends the game this run started, prints the phase times
#
# Everything here is opt-in through env; the player's defaults are untouched.
# FS_PAD1 / FS_PAD2: pad files for P1 (PS3_PAD_FILE) and P2 (PS3RECOMP_COOP_P2_FILE), the PS3_PAD_FILE format.

FS_WORK=${FS_WORK:-/home/th/Documentos/ps3infamou/work}
# Tests load a FIXED save (runs/test_save, gitignored: "23. Energizando Floodtown"), not the player's
# live slot, which changes whenever they play. FS_SAVE_SRC overrides.
if [ -z "${FS_SAVE_SRC:-}" ]; then
    if [ -d "${FS_WORK:-/home/th/Documentos/ps3infamou/work}/runs/test_save" ]; then
        FS_SAVE_SRC=${FS_WORK:-/home/th/Documentos/ps3infamou/work}/runs/test_save
    else
        FS_SAVE_SRC=/home/th/Documentos/ps3infamou/gamedata/dev_hdd0/home/00000001/savedata
    fi
fi
FS_MAX_GAMES=${FS_MAX_GAMES:-2}

fs_now() { date +%s.%N | cut -c1-14; }

# the player's game (work/play.sh) blocks; other agents' test instances only count against the cap
fs_guard() {
    if pgrep -f "work/[p]lay.sh" >/dev/null; then echo "fast_start: the player's game is running, not starting" >&2; return 2; fi
    while [ "$(pgrep -x MyGameRecomp | wc -l)" -ge "$FS_MAX_GAMES" ]; do sleep 5; done
    return 0
}

fs_new_run() {
    FS_OUT=$FS_WORK/runs/${1:-run}_$(date +%H%M%S)_$$
    mkdir -p "$FS_OUT/save" "$FS_OUT/shots"
    cp -a "$FS_SAVE_SRC/." "$FS_OUT/save/"
    FS_LOG=$FS_OUT/game.log; FS_MARKS=$FS_OUT/marks.txt
    FS_PAD1=$FS_OUT/p1.txt; FS_PAD2=$FS_OUT/p2.txt; : > "$FS_PAD1"; : > "$FS_PAD2"; : > "$FS_MARKS"
    export FS_OUT FS_LOG FS_MARKS FS_PAD1 FS_PAD2
}

# The test env. Each value can be overridden by the caller's env.
fs_env() {
    export PS3_SAVEDATA_ROOT="$FS_OUT/save"
    export PS3_SKIP_LAUNCHER=1                 # no launcher window: straight into the game
    export PS3_SYS_LANG=${PS3_SYS_LANG:-pt} PS3_VERBOSE=${PS3_VERBOSE:-0}
    export SDL_NO_SIGNAL_HANDLERS=1 SDL_AUDIODRIVER=${SDL_AUDIODRIVER:-dummy}
    export PS3RECOMP_VK_GUEST_PROGRAMS=1 PS3RECOMP_VK_WINDOW=1 PS3RECOMP_ENG_FPSLOG=1
    export PS3RECOMP_TEST_FAST=1               # marks the run as a test (logs, fast paths keyed on it)
    export PS3RECOMP_TEST_SKIP_MOVIES=${PS3RECOMP_TEST_SKIP_MOVIES-splash_}   # the boot logo movie (sys_fs.c); empty = keep it
    export PS3RECOMP_FPS_LIMIT=${PS3RECOMP_FPS_LIMIT:-0}                 # no cap: loads and movies run as fast as they can
    export PS3RECOMP_COOP_SPAWN_DELAY_MS=${PS3RECOMP_COOP_SPAWN_DELAY_MS:-4000}   # player: 30000 after the hero (3000 measured fine)
    export PS3RECOMP_COOP_SKILLS_DELAY_MS=${PS3RECOMP_COOP_SKILLS_DELAY_MS:-1000} # player: 5000 after the spawn
    export PS3_PAD_FILE="$FS_PAD1" PS3RECOMP_COOP_P2_FILE="$FS_PAD2"
}

# the first time each phase line shows up, seconds since launch, into $FS_MARKS
fs_marks_follow() {
    local t0=$1 pid=$2
    tail -n +1 -F --pid="$pid" "$FS_LOG" 2>/dev/null | while IFS= read -r l; do
        case "$l" in
            *"[ui] ready"*)                 k=window ;;
            *"pipe-warm] "*"built in"*)      k=pipelines ;;
            *"splash_america.bik"*)         k=splash_movie ;;
            *"[coop] CHero ctor this="*)    k=hero ;;
            *"world, 0 light"*)             k=world_frames ;;
            *"get_pos(hero) hook live"*)    k=coop_gate ;;
            *"site: hero 2 ="*)             k=p2_spawned ;;
            *"view2: start"*)               k=view2 ;;
            *"split: frames/5s"*)           k=split_frames ;;
            *) continue ;;
        esac
        grep -q "^$k " "$FS_MARKS" 2>/dev/null && continue
        LC_ALL=C printf '%s %.1f\n' "$k" "$(echo "$(fs_now) - $t0" | bc)" >> "$FS_MARKS"
    done
}

fs_launch() {
    FS_T0=$(fs_now)
    ( cd "$FS_WORK/.." && env "$@" timeout -k 5 "${TMAX:-480}" "${BIN:-$FS_WORK/port/build-vk/MyGameRecomp}" disc/PS3_GAME/USRDIR/EBOOT.elf > "$FS_LOG" 2>&1 ) &
    FS_PID=$!
    fs_marks_follow "$FS_T0" "$FS_PID" > /dev/null 2>&1 &   # tail ends with the game
    FS_MARKS_PID=$!
    export FS_T0 FS_PID FS_MARKS_PID
}

# wait for a log line (regex) or the game to end; 0 found, 1 not
fs_wait() {
    local re=$1 max=${2:-120} i=0
    while [ "$i" -lt "$((max * 2))" ]; do
        grep -qE "$re" "$FS_LOG" 2>/dev/null && return 0
        kill -0 "$FS_PID" 2>/dev/null || return 1
        sleep 0.5; i=$((i + 1))
    done
    return 1
}

# The world is up: the hero exists and frames draw the world. If the game sits on a title/continue screen
# instead (no hero after FS_PRESS_AFTER s), CROSS is pressed on P1's pad every 3 s until it does.
fs_wait_world() {
    local max=${1:-180} t=0 pressed=0
    while [ "$t" -lt "$max" ]; do
        grep -q "CHero ctor this=" "$FS_LOG" 2>/dev/null && grep -qE "frames in 10s: [1-9][0-9]* world" "$FS_LOG" 2>/dev/null && return 0
        kill -0 "$FS_PID" 2>/dev/null || return 1
        if [ "$t" -ge "${FS_PRESS_AFTER:-40}" ] && [ $((t % 3)) -eq 0 ]; then
            echo CROSS > "$FS_PAD1"; sleep 0.3; : > "$FS_PAD1"; pressed=$((pressed + 1))
            echo "fast_start: no hero after ${t} s, CROSS on P1 (${pressed})" >&2
        fi
        sleep 1; t=$((t + 1))
    done
    return 1
}

fs_stop() {
    local c; c=$(pgrep -P "$FS_PID" | head -1)
    [ -n "$c" ] && kill "$(pgrep -P "$c" | head -1)" 2>/dev/null
    [ -n "$c" ] && kill "$c" 2>/dev/null
    wait "$FS_PID" 2>/dev/null
    sleep 1; kill "$FS_MARKS_PID" 2>/dev/null
    fs_report
}

fs_report() {
    echo "fast_start: phases (s since launch): $(tr '\n' ' ' < "$FS_MARKS")"
    [ -s "$FS_LOG.crash.txt" ] && echo "fast_start: CRASH report $FS_LOG.crash.txt"
}
