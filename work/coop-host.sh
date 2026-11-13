#!/usr/bin/env bash
# Online co-op, host side: the friend joins this world (docs/coop/REMOTE_SESSION.md). Keyboard and
# mouse (or the first pad, without PS3RECOMP_PAD_FIRST_PORT) is P1; the friend's controller is P2.
# The friend needs this machine's pairing code: [coop] code in user/settings.ini (made the first
# time), or PS3RECOMP_COOP_CODE; the log says it ("[coop session] pairing code ...").
export PS3RECOMP_COOP_MODE=stream PS3RECOMP_COOP_REMOTE=host PS3RECOMP_COOP_VIEW2=1
export PS3RECOMP_COOP_HOST="${PS3RECOMP_COOP_HOST:-47100}"
exec "$(dirname "$0")/play.sh" "$@"
