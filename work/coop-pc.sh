#!/usr/bin/env bash
# inFAMOUS 2 co-op, PC side: sends to the ROG (tailscale) port 47001
ROG_IP="${COOP_ROG_IP:-100.87.111.54}"
export PS3RECOMP_COOP_PROBE=1 PS3RECOMP_COOP_PUPPET=1
export PS3RECOMP_COOP_SEND="$ROG_IP:47001" PS3RECOMP_COOP_RECV=47000
exec "$(dirname "$0")/play.sh" "$@"
