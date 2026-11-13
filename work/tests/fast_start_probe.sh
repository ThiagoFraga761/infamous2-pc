#!/usr/bin/env bash
# Launch-to-ready timing with tests/lib_fast_start.sh: starts the game with the test env in local co-op
# split screen, waits for the world, P2's view and the first split frames, prints the phase times and stops.
# Env overrides pass through (PS3RECOMP_COOP_SPAWN_DELAY_MS=3000, PS3RECOMP_TEST_SKIP_MOVIES=, ...).
set -u
. "$(dirname "$(readlink -f "$0")")/lib_fast_start.sh"
fs_guard || exit 2
fs_new_run fastprobe
fs_env
TMAX=${TMAX:-240} fs_launch PS3RECOMP_COOP_MODE=stream PS3RECOMP_COOP_VIEW2=1 PS3RECOMP_COOP_SPLIT=1
ok=0
fs_wait_world 200 && fs_wait 'view2: start' 120 && fs_wait 'split: frames/5s|split: on' 30 && ok=1
echo "fast_start_probe: ready=$ok at $(echo "$(fs_now) - $FS_T0" | bc | cut -d. -f1) s"
sleep 3
fs_stop
grep -E "hidden \(PS3RECOMP_TEST_SKIP_MOVIES\)|test: P2|site: hero 2" "$FS_LOG" | cut -c1-160
echo "log: $FS_LOG"
