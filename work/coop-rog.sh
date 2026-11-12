#!/usr/bin/env bash
# inFAMOUS 2 co-op, ROG side. Add this file to Steam as a non-Steam game so Steam
# Input hands the game a clean controller. This side sends to the PC (tailscale)
# port 47000 and listens on 47001.
PC_IP="${COOP_PC_IP:-100.94.17.13}"
export PS3RECOMP_COOP_PROBE=1 PS3RECOMP_COOP_PUPPET=1
export PS3RECOMP_COOP_SEND="$PC_IP:47000" PS3RECOMP_COOP_RECV=47001
exec "$(dirname "$0")/play.sh" "$@"
