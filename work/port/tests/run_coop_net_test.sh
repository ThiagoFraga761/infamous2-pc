#!/bin/sh
# Builds and runs the coop_net, coop_follow and coop_session tests. Output binary goes to a private temp dir.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
extra=""
case "$(uname -s)" in MINGW*|MSYS*) extra="-lws2_32" ;; esac
cc -std=gnu11 -O2 -Wall -Wextra -Werror -pthread -DCOOP_NET_TEST \
   "$here/coop_net_test.c" "$here/../coop_net.c" "$here/../coop_follow.c" -o "$out/coop_net_test" -lm $extra
"$out/coop_net_test"
# The remote session (coop_session.c) on localhost: handshake, refusals, ping, reconnect, input.
cc -std=gnu11 -O2 -Wall -Wextra -Werror -pthread \
   "$here/coop_session_test.c" "$here/../coop_session.c" "$here/../coop_auth.c" -o "$out/coop_session_test" $extra
"$out/coop_session_test" 2>/dev/null
