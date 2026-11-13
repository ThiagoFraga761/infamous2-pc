#!/usr/bin/env bash
# Online co-op, friend side: no game boot, the host's P2 view as video and its sound, this
# machine's pad (or keyboard and mouse) as P2.
# Usage: coop-join.sh [host-ip[:port][#CODE]] [CODE]
#   (default host: COOP_HOST_IP or the PC's Tailscale IP; the code: the second argument,
#    PS3RECOMP_COOP_CODE, or the one saved in user/settings.ini for that host)
# Prefers infamous_join (the JOIN-only client, no game in it) when it is built.
D="$(cd "$(dirname "$0")" && pwd)"
HOST="${1:-${COOP_HOST_IP:-100.94.17.13}}"
[ -n "${2:-}" ] && export PS3RECOMP_COOP_CODE="$2"
export LD_LIBRARY_PATH="$D/port/build-vk/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"   # bundled FFmpeg, if any
cd "$D" || exit 1
if [ -x ./port/build-vk/infamous_join ]; then exec ./port/build-vk/infamous_join "$HOST"; fi
exec ./port/build-vk/MyGameRecomp --join "$HOST"
