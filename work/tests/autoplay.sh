#!/usr/bin/env bash
# Autoplay bot launcher (tests/autoplay.py): plays the game for a long session with a copy of the save and
# writes runs/autoplay_<mode>_<time>/report.md.
#
#   tests/autoplay.sh solo 25            # 25 min, P1 only
#   tests/autoplay.sh coop 25 --seed 7   # split screen, P1 + P2 (clone)
#   tests/autoplay.sh coop 0 --replay runs/autoplay_coop_X/failures/004_p2_stuck/inputs.jsonl
#
# Never beside the player's game (work/play.sh): refuses to start, and a running session ends cleanly when
# the player starts one. At most 2 games on the machine; holds /tmp/infamous-perf.lock shared (in Python).
set -u
MODE=${1:-solo}; MIN=${2:-25}; shift 2 2>/dev/null || shift $#
if pgrep -f "work/[p]lay.sh" >/dev/null; then echo "autoplay: the player's game is running, not starting" >&2; exit 2; fi
[ "$MIN" = 0 ] && MIN=10
exec python3 "$(dirname "$(readlink -f "$0")")/autoplay.py" --mode "$MODE" --minutes "$MIN" "$@"
