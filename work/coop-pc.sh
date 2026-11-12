#!/usr/bin/env bash
# inFAMOUS 2 co-op over the network, PC side (docs/coop/NET_V2.md, M1). Each machine runs its
# own world; the other player is a clone driven through pad port 1 by their real input (buttons
# and both sticks, the stick turned from their camera into ours), pulled toward their position
# and snapped when it strays. Sends to the ROG (tailscale) port 47001, listens on 47000.
# PS3RECOMP_COOP_NET_PAD=0 brings back the old velocity-driven shadow pad.
ROG_IP="${COOP_ROG_IP:-100.87.111.54}"
export PS3RECOMP_COOP_MODE=net
export PS3RECOMP_COOP_SEND="$ROG_IP:47001" PS3RECOMP_COOP_RECV=47000
unset PS3RECOMP_PAD_FIRST_PORT   # this machine's pad is player 1 (port 0); port 1 belongs to the network
exec "$(dirname "$0")/play.sh" "$@"
