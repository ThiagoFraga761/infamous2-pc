#!/usr/bin/env bash
# Tests for tools/setup (the installer core): builds it, then runs the CLI on
# fake dumps, a large file (hash vs sha256sum), the portable-folder init and,
# with SETUP_TEST_NET=1, a real https download.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
B="${SETUP_BUILD:-/tmp/setup-build}"
cmake -S "$ROOT/tools/setup" -B "$B" -G Ninja >/dev/null && cmake --build "$B" >/dev/null || { echo "build failed"; exit 1; }
S="$B/infamous2-setup"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
fail=0
ok()  { echo "ok   $1"; }
bad() { echo "FAIL $1"; fail=1; }
expect_rc() { local want="$1" name="$2"; shift 2; "$@" >"$T/out" 2>&1; local rc=$?; [ "$rc" = "$want" ] && ok "$name" || { bad "$name (rc=$rc, wanted $want)"; sed 's/^/     /' "$T/out"; }; }
field() { python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))[sys.argv[2]])' "$T/out" "$1"; }

# detect
"$S" detect --path "$T" --json >"$T/out" 2>&1; rc=$?; { [ $rc = 0 ] || [ $rc = 1 ]; } && ok "detect runs (rc=$rc)" || bad "detect rc=$rc"
python3 -c 'import json; json.load(open("'"$T"'/out"))' && ok "detect json parses" || bad "detect json parses"
[ "$(field threads)" = "$(nproc)" ] && ok "detect threads == nproc" || bad "detect threads"
disk=$(df -Pm "$T" | awk 'NR==2{print $4}'); got=$(field disk_free_mb)
[ "$(( got - disk ))" -ge -8 ] && [ "$(( got - disk ))" -le 8 ] && ok "detect disk_free_mb matches df" || bad "disk_free_mb $got vs df $disk"
"$S" detect --path "$T/not/yet/made" >/dev/null 2>&1; rc=$?; { [ $rc = 0 ] || [ $rc = 1 ]; } && ok "detect on a missing path" || bad "detect missing path rc=$rc"
(cd "$T" && "$S" detect --path nothere --json >"$T/out" 2>&1); got=$(field disk_free_mb); disk=$(df -Pm "$T" | awk 'NR==2{print $4}'); [ "$(( got - disk ))" -ge -8 ] && [ "$(( got - disk ))" -le 8 ] && ok "relative missing path measures the cwd disk" || bad "relative path disk $got vs $disk"
expect_rc 2 "detect bad flag" "$S" detect --bogus

# check-game on a fake dump
D="$T/dump"; mkdir -p "$D/PS3_GAME/USRDIR"; echo "TITLE_ID BCUS98125" > "$D/PS3_GAME/PARAM.SFO"
head -c 3000 /dev/urandom > "$D/PS3_GAME/USRDIR/EBOOT.elf"
want=$(sha256sum "$D/PS3_GAME/USRDIR/EBOOT.elf" | cut -c1-64)
expect_rc 1 "wrong version is refused" "$S" check-game "$D"
expect_rc 0 "matching hash accepted" "$S" check-game "$D" --expect "$want" --json
[ "$(field status)" = ok ] && [ "$(field sha256)" = "$want" ] && [ "$(field param_sfo_ok)" = True ] && ok "check-game json fields" || bad "check-game json fields"
expect_rc 0 "EBOOT.elf path itself" "$S" check-game "$D/PS3_GAME/USRDIR/EBOOT.elf" --expect "$want"
expect_rc 0 "parent folder of the dump found" "$S" check-game "$T" --expect "$want"
expect_rc 0 "PS3_GAME folder given directly" "$S" check-game "$D/PS3_GAME" --expect "$want" --json
[ "$(field param_sfo_ok)" = True ] && ok "param_sfo read from PS3_GAME itself" || bad "param_sfo from PS3_GAME"
mv "$D/PS3_GAME/USRDIR/EBOOT.elf" "$D/PS3_GAME/USRDIR/eboot.ELF"; expect_rc 0 "EBOOT.elf found case-insensitively" "$S" check-game "$D" --expect "$want"; mv "$D/PS3_GAME/USRDIR/eboot.ELF" "$D/PS3_GAME/USRDIR/EBOOT.elf"
python3 - "$T" <<'PY'
import os,sys
os.mkdir(os.path.join(sys.argv[1].encode(),b"bad\xff\xfe"))
PY
"$S" check-game "$T/bad"* --json >"$T/out" 2>&1; python3 -c 'import json;json.load(open("'"$T"'/out"))' && ok "json survives odd path bytes" || bad "json with odd path bytes"
E="$T/enc"; mkdir -p "$E/PS3_GAME/USRDIR"; head -c 100 /dev/urandom > "$E/PS3_GAME/USRDIR/EBOOT.BIN"
expect_rc 1 "encrypted-only dump" "$S" check-game "$E" --json; [ "$(field status)" = encrypted ] && ok "status encrypted" || bad "status encrypted"
expect_rc 1 "missing path" "$S" check-game "$T/nope" --json; [ "$(field status)" = not-found ] && ok "status not-found" || bad "status not-found"
touch "$T/g.PKG"; expect_rc 1 "pkg unsupported" "$S" check-game "$T/g.PKG" --json; [ "$(field status)" = unsupported ] && ok "status unsupported" || bad "status unsupported"
touch "$T/g.ISO"; expect_rc 1 "empty .iso is not a disc image" "$S" check-game "$T/g.ISO" --json; [ "$(field status)" = not-found ] && ok "status not-found for junk iso" || bad "junk iso status"
expect_rc 2 "check-game without path" "$S" check-game
# the real dump, if this checkout has one
if [ -f "$ROOT/disc/PS3_GAME/USRDIR/EBOOT.elf" ]; then expect_rc 0 "real dump matches built-in hash" "$S" check-game "$ROOT/disc"; fi

# hashing a large file against sha256sum (exercises the block loop and padding)
for n in 0 1 55 56 63 64 65 1048576 104857601; do
  head -c "$n" /dev/urandom > "$T/h.bin"; mkdir -p "$T/h/PS3_GAME/USRDIR"; cp "$T/h.bin" "$T/h/PS3_GAME/USRDIR/EBOOT.elf"
  w=$(sha256sum "$T/h.bin" | cut -c1-64)
  "$S" check-game "$T/h" --expect "$w" >/dev/null 2>&1 && ok "sha256 of $n bytes" || bad "sha256 of $n bytes"
done

# fetch: rejections that need no network
expect_rc 1 "fetch refuses http" "$S" fetch http://example.com/x "$(printf 0%.0s {1..64})" "$T/x"
expect_rc 1 "fetch refuses a short hash" "$S" fetch https://example.com/x abc "$T/x"
expect_rc 1 "fetch refuses uppercase hash" "$S" fetch https://example.com/x "$(printf A%.0s {1..64})" "$T/x"
[ ! -e "$T/x" ] && ok "nothing left behind by refusals" || bad "stray file"
if [ "${SETUP_TEST_NET:-0}" = 1 ]; then
  curl -fsSL https://example.com -o "$T/ref.html" && h=$(sha256sum "$T/ref.html" | cut -c1-64)
  expect_rc 0 "fetch verified download" "$S" fetch https://example.com "$h" "$T/dl/ex.html"
  expect_rc 1 "fetch hash mismatch" "$S" fetch https://example.com "$(printf 0%.0s {1..64})" "$T/dl/bad.html"
  [ ! -e "$T/dl/bad.html" ] && [ ! -e "$T/dl/bad.html.part" ] && ok "mismatch leaves no file" || bad "mismatch left a file"
fi

# init
expect_rc 0 "init" "$S" init "$T/portable/nested"
for d in game user mods cache logs; do [ -d "$T/portable/nested/$d" ] || bad "init missing $d"; done
python3 -c 'import json; j=json.load(open("'"$T"'/portable/nested/setup.json")); assert j["schema"]==1 and j["preset"] in ("standard","low-end")' && ok "setup.json valid" || bad "setup.json invalid"
expect_rc 0 "init twice" "$S" init "$T/portable/nested"
[ ! -e "$T/portable/nested/setup.json.tmp" ] && ok "no temp file left" || bad "temp file left"

[ "$fail" = 0 ] && echo "ALL PASSED" || { echo "FAILURES"; exit 1; }
