#!/usr/bin/env bash
# inFAMOUS 2 co-op over the network, ROG side (docs/coop/NET_V2.md, M1). Add this file to Steam
# as a non-Steam game so Steam Input hands the game a clean controller. Each machine runs its own
# world; the other player is a clone driven through pad port 1 by their real input. This side
# sends to the PC (tailscale) port 47000 and listens on 47001. Both sides must run the same build
# (packet version 2). PS3RECOMP_COOP_NET_PAD=0 brings back the old velocity-driven shadow pad.
PC_IP="${COOP_PC_IP:-100.94.17.13}"
export PS3RECOMP_COOP_MODE=net
export PS3RECOMP_COOP_SEND="$PC_IP:47000" PS3RECOMP_COOP_RECV=47001
unset PS3RECOMP_PAD_FIRST_PORT   # this machine's pad is player 1 (port 0); port 1 belongs to the network
exec "$(dirname "$0")/play.sh" "$@"
