#!/usr/bin/env bash
# Online co-op, friend side: no game boot, the host's P2 view as video, this machine's pad as P2.
# Usage: coop-join.sh [host-ip[:port]]   (default: COOP_HOST_IP or the PC's Tailscale IP)
D="$(cd "$(dirname "$0")" && pwd)"
HOST="${1:-${COOP_HOST_IP:-100.94.17.13}}"
export LD_LIBRARY_PATH="$D/port/build-vk/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"   # bundled FFmpeg, if any
cd "$D" && exec ./port/build-vk/MyGameRecomp --join "$HOST"
