#!/usr/bin/env bash
# Tests for the installer's ISO reader, import pipeline and decrypt step
# (tools/setup). Needs genisoimage. The real-decrypt test needs disc/ and
# either rpcs3 on PATH or the net.rpcs3.RPCS3 flatpak with firmware.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
B="${SETUP_BUILD:-/tmp/setup-build}"
cmake -S "$ROOT/tools/setup" -B "$B" -G Ninja >/dev/null && cmake --build "$B" >/dev/null || { echo "build failed"; exit 1; }
S="$B/infamous2-setup"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
fail=0
ok()  { echo "ok   $1"; }
bad() { echo "FAIL $1"; fail=1; }
rc_is() { local want="$1" name="$2"; shift 2; "$@" >"$T/out" 2>&1; local rc=$?; [ "$rc" = "$want" ] && ok "$name" || { bad "$name (rc=$rc, wanted $want)"; sed 's/^/     /' "$T/out" | head -5; }; }
field() { python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))[sys.argv[2]])' "$T/out" "$1"; }

# a fake game: PARAM.SFO, an "ELF", nested files, an empty dir, mixed-case names
G="$T/game"; mkdir -p "$G/PS3_GAME/USRDIR/movies/intro" "$G/PS3_GAME/USRDIR/Empty"
printf '\0PSF\1\1\0\0BCUS98125' > "$G/PS3_GAME/PARAM.SFO"
{ printf '\x7fELF'; head -c 70000 /dev/urandom; } > "$G/PS3_GAME/USRDIR/EBOOT.elf"
head -c 5000000 /dev/urandom > "$G/PS3_GAME/USRDIR/movies/intro/Big_Movie.pam"
echo hi > "$G/PS3_GAME/USRDIR/readme.txt"
want=$(sha256sum "$G/PS3_GAME/USRDIR/EBOOT.elf" | cut -c1-64)

# --- ISO reader
genisoimage -quiet -J -joliet-long -R -o "$T/joliet.iso" "$G" 2>/dev/null
rc_is 0 "iso-ls (joliet)" "$S" iso-ls "$T/joliet.iso"
grep -q 'PS3_GAME/USRDIR/movies/intro/Big_Movie.pam' "$T/out" && ok "joliet keeps real mixed-case names" || bad "joliet names"
grep -q '^d .*PS3_GAME/USRDIR/Empty' "$T/out" && ok "empty dir listed" || bad "empty dir"
genisoimage -quiet -iso-level 3 -o "$T/plain.iso" "$G" 2>/dev/null
rc_is 0 "iso-ls (plain ISO 9660, no joliet)" "$S" iso-ls "$T/plain.iso"
rc_is 0 "check-game on iso" "$S" check-game "$T/joliet.iso" --json; [ "$(field status)" = image ] && ok "status image" || bad "status image"
echo x > "$T/junk.iso"; rc_is 1 "junk .iso refused" "$S" iso-ls "$T/junk.iso"
head -c 3000000 "$T/joliet.iso" > "$T/trunc.iso"; rc_is 1 "truncated iso refused" "$S" import "$T/trunc.iso" --game "$T/o1" --expect "$want"

# --- import: iso and folder give byte-identical trees
rc_is 0 "import joliet iso" "$S" import "$T/joliet.iso" --game "$T/o2" --expect "$want"
diff -r "$G/PS3_GAME" "$T/o2/PS3_GAME" >/dev/null && ok "iso import is byte-identical" || bad "iso import differs"
rc_is 0 "import folder" "$S" import "$G" --game "$T/o3" --expect "$want"
diff -r "$G/PS3_GAME" "$T/o3/PS3_GAME" >/dev/null && ok "folder import is byte-identical" || bad "folder import differs"
rc_is 0 "import again is a no-op" "$S" import "$G" --game "$T/o3" --expect "$want"; grep -q 'already imported' "$T/out" && ok "says already imported" || bad "no-op message"
find "$T/o2" "$T/o3" -name '*.part' | grep -q . && bad "leftover .part" || ok "no .part left"
rc_is 0 "import the PS3_GAME folder itself" "$S" import "$G/PS3_GAME" --game "$T/o4" --expect "$want"

# --- refusals
rc_is 1 "wrong version refused, elf removed" "$S" import "$G" --game "$T/o5"; [ ! -e "$T/o5/PS3_GAME/USRDIR/EBOOT.elf" ] && ok "bad EBOOT.elf not left behind" || bad "bad elf left"
E="$T/enc"; mkdir -p "$E/PS3_GAME/USRDIR"; head -c 600 /dev/urandom > "$E/PS3_GAME/PARAM.SFO"; echo a > "$E/PS3_GAME/USRDIR/EBOOT.BIN"
genisoimage -quiet -J -o "$T/enc.iso" "$E" 2>/dev/null
rc_is 1 "encrypted-looking iso refused" "$S" import "$T/enc.iso" --game "$T/o6"; grep -qi 'encrypted' "$T/out" && ok "says why" || bad "encrypted message"
rc_is 1 "encrypted-looking iso status" "$S" check-game "$T/enc.iso" --json; [ "$(field status)" = encrypted ] && ok "status encrypted" || bad "iso status encrypted"

# a name that would leave the destination ("..") must be refused, nothing written outside
mkdir -p "$T/evil/PS3_GAME"; printf '\0PSF' > "$T/evil/PS3_GAME/PARAM.SFO"; echo pwn > "$T/evil/PS3_GAME/XX"
genisoimage -quiet -iso-level 1 -o "$T/evil.iso" "$T/evil" 2>/dev/null
python3 - "$T/evil.iso" <<'PY'
import sys
p=sys.argv[1]; b=bytearray(open(p,'rb').read()); i=b.find(b"XX.;1")
assert i>0; b[i:i+2]=b".."; open(p,'wb').write(b)
PY
mkdir -p "$T/o7"; rc_is 1 "path-traversal name refused" "$S" import "$T/evil.iso" --game "$T/o7/game" --expect "$want"
grep -qi 'unsafe' "$T/out" && ok "says unsafe name" || bad "unsafe message"
[ ! -e "$T/o7/PS3_GAME" ] && [ ! -e "$T/pwn" ] && ok "nothing written outside" || bad "wrote outside"

# --- decrypt step
rc_is 0 "decrypt passes an ELF through" "$S" decrypt "$G/PS3_GAME/USRDIR/EBOOT.elf" "$T/d/out.elf"; cmp -s "$G/PS3_GAME/USRDIR/EBOOT.elf" "$T/d/out.elf" && ok "passthrough is identical" || bad "passthrough differs"
rc_is 1 "decrypt refuses a file that is not a SELF" "$S" decrypt "$T/junk.iso" "$T/d/x.elf"; grep -q "neither an ELF" "$T/out" && ok "no RPCS3 launched for junk" || bad "junk message"
printf "SCE\0junk" > "$T/fake.self"
rc_is 1 "decrypt without a usable provider" "$S" decrypt "$T/fake.self" "$T/d/x.elf" --rpcs3 /nonexistent/rpcs3; grep -q 'no decryptor' "$T/out" && ok "tells how to fix" || bad "no-provider message"
rc_is 1 "decrypt of a missing file" "$S" decrypt "$T/none" "$T/d/y"

# --- review hardening
mkdir -p "$T/real_target" "$T/sl"; ln -s "$T/real_target" "$T/sl/PS3_GAME"
rc_is 1 "symlinked PS3_GAME destination refused" "$S" import "$G" --game "$T/sl" --expect "$want"; grep -q symlink "$T/out" && ok "says symlink" || bad "symlink message"
[ -z "$(ls -A "$T/real_target")" ] && ok "nothing written through the symlink" || bad "wrote through symlink"
printf '#!/bin/sh\nsleep 60\n' > "$T/slow_rpcs3"; chmod +x "$T/slow_rpcs3"
XDG_RUNTIME_DIR="$T" "$S" decrypt "$T/fake.self" "$T/d/z.elf" --rpcs3 "$T/slow_rpcs3" >/dev/null 2>&1 & sp=$!
sleep 1.5; kill -INT $sp; t0=$SECONDS; wait $sp; rc=$?
[ $((SECONDS - t0)) -le 4 ] && ok "Ctrl-C stops a running decryptor quickly" || bad "Ctrl-C took too long"
pgrep -f "$T/slow_rpcs3" >/dev/null && bad "decryptor still running after Ctrl-C" || ok "no orphan decryptor"
ls -d "$T"/infamous2-setup-* >/dev/null 2>&1 && bad "scratch folder left after Ctrl-C" || ok "scratch folder removed after Ctrl-C"

# --- the real thing: encrypted EBOOT.BIN -> EBOOT.elf with the built-in hash
if [ -f "$ROOT/disc/PS3_GAME/USRDIR/EBOOT.BIN" ] && { command -v rpcs3 >/dev/null || flatpak info net.rpcs3.RPCS3 >/dev/null 2>&1; }; then
  R="$T/real"; mkdir -p "$R/PS3_GAME/USRDIR"; cp "$ROOT/disc/PS3_GAME/PARAM.SFO" "$R/PS3_GAME/"; cp "$ROOT/disc/PS3_GAME/USRDIR/EBOOT.BIN" "$R/PS3_GAME/USRDIR/"
  rc_is 0 "real EBOOT.BIN decrypted and verified" "$S" import "$R" --game "$T/o8"
  [ "$(sha256sum "$T/o8/PS3_GAME/USRDIR/EBOOT.elf" | cut -c1-64)" = bd4569d249e901449f2e0f6e3a289387af48cb02f637ba8ef950c13c5eb8c2a0 ] && ok "hash matches BCUS98125 01.00" || bad "real hash"
  ls "$HOME/.var/app/net.rpcs3.RPCS3/data" 2>/dev/null | grep -q infamous2-setup && bad "work folder left in RPCS3 data" || ok "scratch folder cleaned"
else
  echo "skip real decrypt (no disc/ or no RPCS3)"
fi

[ "$fail" = 0 ] && echo "ALL PASSED" || { echo "FAILURES"; exit 1; }
