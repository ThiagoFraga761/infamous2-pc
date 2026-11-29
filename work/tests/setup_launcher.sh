#!/usr/bin/env bash
# Tests for tools/setup's launcher window, run offscreen (SDL_VIDEODRIVER=offscreen):
# every screen renders to a non-blank image in both languages, the install flow
# runs without clicks on a real encrypted EBOOT.BIN (if disc/ and RPCS3 exist)
# up to the kit's --check, and a bad game / a SIGTERM end the process cleanly.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
B="${SETUP_BUILD:-/tmp/setup-build}"
cmake -S "$ROOT/tools/setup" -B "$B" -G Ninja >/dev/null && cmake --build "$B" >/dev/null || { echo "build failed"; exit 1; }
L="$B/infamous2-launcher"; [ -x "$L" ] || { echo "skip: launcher not built (SDL2 or ImGui missing)"; exit 0; }
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
export SDL_VIDEODRIVER=offscreen
fail=0
ok()  { echo "ok   $1"; }
bad() { echo "FAIL $1"; fail=1; }

# screens render, are not blank, and differ between screens
for lang in en pt; do
  for sc in pc game install play; do
    extra=""; [ $sc = install ] && extra="--demo"; [ $sc = game ] && extra="--game $ROOT"
    timeout 60 "$L" --dir "$T/p" --root "$ROOT" --lang $lang --screen $sc --screenshot "$T/$lang-$sc.bmp" $extra >/dev/null 2>&1
    python3 - "$T/$lang-$sc.bmp" <<'PY' && ok "$lang/$sc renders" || bad "$lang/$sc renders"
import sys
from PIL import Image
im=Image.open(sys.argv[1]).convert("RGB"); assert im.size[0]>=800 and im.size[1]>=500
cols=im.getcolors(1<<20); assert cols and len(cols)>40, "blank-looking frame"
PY
  done
done
python3 - "$T" <<'PY' && ok "screens differ from each other" || bad "screens identical"
import sys,hashlib
h={n:hashlib.sha256(open(f"{sys.argv[1]}/en-{n}.bmp","rb").read()).hexdigest() for n in ("pc","game","install","play")}
assert len(set(h.values()))==4
PY
timeout 60 "$L" --dir "$T/p" --karma --screen pc --screenshot "$T/karma.bmp" >/dev/null 2>&1
cmp -s "$T/karma.bmp" "$T/en-pc.bmp" && bad "karma theme changes nothing" || ok "karma theme changes the look"

# a bad game is refused before anything starts
"$L" --dir "$T/p" --game "$T/nothing" --auto-install >/dev/null 2>&1; [ $? = 2 ] && ok "--auto-install refuses a missing game" || bad "auto-install bad game"

# the real flow: encrypted EBOOT.BIN -> copy -> decrypt -> kit --check
if [ -f "$ROOT/disc/PS3_GAME/USRDIR/EBOOT.BIN" ] && { command -v rpcs3 >/dev/null || flatpak info net.rpcs3.RPCS3 >/dev/null 2>&1; }; then
  R="$T/real"; mkdir -p "$R/PS3_GAME/USRDIR"; cp "$ROOT/disc/PS3_GAME/PARAM.SFO" "$R/PS3_GAME/"; cp "$ROOT/disc/PS3_GAME/USRDIR/EBOOT.BIN" "$R/PS3_GAME/USRDIR/"
  timeout 280 "$L" --dir "$T/portable" --root "$ROOT" --game "$R" --auto-install --dry-build >"$T/auto.out" 2>&1; rc=$?
  [ $rc = 0 ] && ok "install flow completes (dry build)" || { bad "install flow rc=$rc"; tail -5 "$T/auto.out" | sed 's/^/     /'; }
  grep -q 'Check done' "$T/auto.out" && ok "kit checks ran on the imported game" || bad "kit checks did not run"
  [ "$(sha256sum "$T/portable/game/PS3_GAME/USRDIR/EBOOT.elf" 2>/dev/null | cut -c1-64)" = bd4569d249e901449f2e0f6e3a289387af48cb02f637ba8ef950c13c5eb8c2a0 ] && ok "decrypted EBOOT.elf has the BCUS98125 hash" || bad "imported hash"
  # SIGTERM while the build script runs ends the process and its children
  rm -rf "$T/portable2"
  mkdir -p "$T/kit/scripts/kit"; printf '#!/bin/sh\necho "==> 1/5  slow"\nsleep 120\n' > "$T/kit/scripts/kit/build-from-my-disc.sh"
  "$L" --dir "$T/portable2" --root "$T/kit" --game "$R" --auto-install >/dev/null 2>&1 & lp=$!
  for i in $(seq 1 60); do pgrep -f "$T/kit/scripts/kit/build-from-my-disc.sh" >/dev/null && break; sleep 1; done
  t0=$SECONDS; kill -TERM $lp; wait $lp 2>/dev/null
  [ $((SECONDS - t0)) -le 5 ] && ok "SIGTERM ends the launcher fast" || bad "SIGTERM too slow"
  pgrep -f "$T/kit/scripts/kit/build-from-my-disc.sh" >/dev/null && bad "build script left running" || ok "no orphan build script"
else
  echo "skip install flow (no disc/ or no RPCS3)"
fi

[ "$fail" = 0 ] && echo "ALL PASSED" || { echo "FAILURES"; exit 1; }
