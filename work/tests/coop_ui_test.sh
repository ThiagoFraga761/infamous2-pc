#!/usr/bin/env bash
# Local co-op UI test: loads a COPY of the newest save in split screen, waits for P2, then drives
# both pads by script (P1: PS3_PAD_FILE, P2: PS3RECOMP_COOP_P2_FILE) through the pause cases and
# reports, per step: whether the world kept running ([coop ticks/2s] hero1 vf83), how far P2's clone
# moved ([coop stats] clone), the pad P2's hero reads (+2B4; 0x00A065F0 = the null pad: its focus was
# taken), what menu2/hud2/focus said, and a PNG of the screen (PS3RECOMP_ENG_SHOT, top = P1, bottom = P2).
# Never alongside the player's game. Extra env (PS3RECOMP_COOP_PAUSE_HERO=p1, ...) passes through.
set -u
# Runs beside one other test instance at most (tests/lib_fast_start.sh), never beside the player's game
# (work/play.sh), and holds the perf lock shared so FPS measurements wait for it (and it for them).
. "$(dirname "$(readlink -f "$0")")/lib_fast_start.sh"
fs_guard || exit 2
if [ -z "${COOP_UI_LOCKED:-}" ]; then COOP_UI_LOCKED=1 exec flock -s /tmp/infamous-perf.lock "$0" "$@"; fi
fs_guard || exit 2
fs_new_run "coopui_${CASES:-pause}"
fs_env
OUT=$FS_OUT; LOG=$FS_LOG; P1=$FS_PAD1; P2=$FS_PAD2; STEPS=$OUT/steps.txt; : > "$STEPS"
# putback: the leash put-back asked while P1 is in the air (coop.c, PS3RECOMP_COOP_TEST_PUTBACK); PUTBACK_RULE=old
# runs the rule before ce9dea7 to see what the case catches. ping: shots every 3 frames (the halves alternate)
[ "${CASES:-pause}" = putback ] && export PS3RECOMP_COOP_TEST_PUTBACK="${PUTBACK_RULE:-1}"
[ "${CASES:-pause}" = ping ] && SHOT_EVERY=${SHOT_EVERY:-3}
# p2powers (docs/coop/P2_POWERS.md): P2's own power set. P2_POWERS=ice|fire|cole|auto (default fire, the side
# the harness save never had); one autosave is asked while P2's power menu holds S, and the save copy's P1
# fields (karma, power flags, loadout) are compared before/after
if [ "${CASES:-pause}" = p2powers ]; then
    export PS3RECOMP_COOP_P2_POWERS="${P2_POWERS:-fire}" PS3RECOMP_COOP_TEST_SAVE=1
    SHOT_EVERY=${SHOT_EVERY:-31}; mkdir -p "$OUT/save_before"; cp -a "$OUT/save/." "$OUT/save_before/"   # odd: the halves alternate
fi
# hurt (docs/coop/SPLIT_UI.md 16): P2 then P1 take a real hit (coop.c PS3RECOMP_COOP_TEST_HURT); the screen fills
# (damage tint, low health) must show in the hurt player's half only. FILL2=0 runs without the per-view fills
if [ "${CASES:-pause}" = hurt ]; then
    export PS3RECOMP_COOP_TEST_HURT="$OUT/hurt.txt" PS3RECOMP_COOP_FILL2="${FILL2:-1}"; : > "$OUT/hurt.txt"; SHOT_EVERY=${SHOT_EVERY:-3}
fi
fs_launch PS3RECOMP_ENG_SHOT="$OUT/shots" PS3RECOMP_ENG_SHOT_EVERY="${SHOT_EVERY:-400}" \
          PS3RECOMP_COOP_MODE=stream PS3RECOMP_COOP_VIEW2=1 PS3RECOMP_COOP_SPLIT=1
TPID=$FS_PID
step() { echo "$(date +%s) $(grep -c . "$LOG") $*" >> "$STEPS"; }
press() { echo "$2" > "$1"; sleep "${3:-0.3}"; : > "$1"; }
walk() { echo "LY=0" > "$1"; sleep "$2"; : > "$1"; }
# readiness, not sleeps: the world, P2's view, then the first split frames
fs_wait_world 240 && fs_wait 'view2: start' 120 && fs_wait 'split: frames/5s|split: on' 30 \
    || { echo "not ready: $(tr '\n' ' ' < "$FS_MARKS")" >> "$STEPS"; fs_stop; exit 1; }
sleep 2
echo "fast_start: first step at $(echo "$(fs_now) - $FS_T0" | bc | cut -d. -f1) s | $(tr '\n' ' ' < "$FS_MARKS")"
if [ "${CASES:-pause}" = p2powers ]; then
# grab: the newest shots now (both halves alternate frame by frame) into $OUT/<name>/ as PNGs
grab() { local d=$OUT/$1; mkdir -p "$d"; for f in $(ls -t "$OUT"/shots/*.ppm 2>/dev/null | head -4); do magick "$f" -resize 1280x "$d/$(basename "${f%.ppm}").png"; done; }
step "P2 walks (baseline)";              walk "$P2" 2; sleep 1
step "P2 holds LEFT (P2's power menu)";  echo "LEFT" > "$P2"; sleep 3; grab menu_p2; sleep 1; : > "$P2"; sleep 2
step "P1 holds LEFT (P1's power menu)";  echo "LEFT" > "$P1"; sleep 3; grab menu_p1; sleep 1; : > "$P1"; sleep 2
for b in R1 R2 L2 TRIANGLE SQUARE "L1 R1" "L1 R2" "L1 L2" "L1 TRIANGLE" "L1 SQUARE" "L1 CROSS"; do
    step "P2 holds $b";                  echo "$b" > "$P2"; sleep 1.2; grab "p2_fire_${b// /_}"; sleep 0.3; : > "$P2"; sleep 2
done
for b in "L1 R1" R2 "L1 R2"; do
    step "P1 holds $b";                  echo "$b" > "$P1"; sleep 1.5; : > "$P1"; sleep 2
done
step "P2 R2 while P1 L1 R1 (same time)"; echo R2 > "$P2"; echo "L1 R1" > "$P1"; sleep 0.8; grab both_fire; sleep 0.7; : > "$P2"; : > "$P1"; sleep 2
step "P2 holds LEFT again";              echo "LEFT" > "$P2"; sleep 3; grab menu_p2_again; sleep 1; : > "$P2"; sleep 3
step "P2 walks at the end";              walk "$P2" 3; sleep 1
elif [ "${CASES:-pause}" = powerspage ]; then
# the powers/XP page (691) opened from inside P2's pause menu (688), then closed back out; and P1 shooting
# and jumping (vibration: no "rumble pattern ... ended" may show)
step "P2 START (pause)";                 press "$P2" START 0.4; sleep 3
step "P2 CROSS on PODERES (691)";        press "$P2" CROSS 0.4; sleep 4
step "P1 walks meanwhile";               walk "$P1" 3; sleep 1
step "P2 CIRCLE (back to pause)";        press "$P2" CIRCLE 0.4; sleep 3
step "P2 CIRCLE (close pause)";          press "$P2" CIRCLE 0.4; sleep 3
step "P2 walks after";                   walk "$P2" 4; sleep 1
step "P1 aims and shoots";               echo "L1 R1" > "$P1"; sleep 2; echo L1 > "$P1"; sleep 0.5; echo "L1 R1" > "$P1"; sleep 2; : > "$P1"; sleep 2
step "P1 jumps (landing)";               press "$P1" CROSS 0.3; sleep 2; press "$P1" CROSS 0.3; sleep 2
step "P2 shoots";                        echo "L1 R1" > "$P2"; sleep 2; : > "$P2"; sleep 2
elif [ "${CASES:-pause}" = map ]; then
# P1's SELECT map (menu 703, a global pause before): P1's own now, P2 keeps playing; then P2's
step "P1 SELECT (map)";                  press "$P1" SELECT 0.4; sleep 4
step "P2 walks while P1 is in the map";  walk "$P2" 5; sleep 1
step "P1 CIRCLE (close map)";            press "$P1" CIRCLE 0.4; sleep 4
step "P1 SELECT again / SELECT closes?"; press "$P1" SELECT 0.4; sleep 3; press "$P1" SELECT 0.4; sleep 3
step "P2 walks after P1's map";          walk "$P2" 5; sleep 1
step "P1 SELECT while P2 holds SQUARE";  echo SQUARE > "$P2"; sleep 0.3; press "$P1" SELECT 0.4; sleep 1; : > "$P2"; sleep 3
step "P2 walks while P1 is in the map";  walk "$P2" 4; sleep 1
step "P1 CIRCLE (close)";                press "$P1" CIRCLE 0.4; sleep 3
step "P2 SELECT (P2's map)";             press "$P2" SELECT 0.4; sleep 4
step "P1 walks? (world runs)";           sleep 3
step "P2 CIRCLE (close)";                press "$P2" CIRCLE 0.4; sleep 3
step "P2 walks at the end";              walk "$P2" 5; sleep 1
elif [ "${CASES:-pause}" = ping ]; then
# P2's power menu (LEFT held) and walk; then a ping by each player. Shots every 3 frames alternate between the
# halves; the ones from 0.3 s to 3 s after each ping go to ping_pN/ (and a sheet ping_pN.png), the rest are
# pruned as the run goes (a PPM is 5 MB)
( while kill -0 "$TPID" 2>/dev/null; do touch -d '6 seconds ago' "$OUT/.prune"; find "$OUT/shots" -maxdepth 1 -name '*.ppm' ! -newer "$OUT/.prune" -delete 2>/dev/null; sleep 2; done ) &
PRUNE=$!
keep() { local d=$OUT/$1; mkdir -p "$d"; touch -d "@$2" "$OUT/.keep"; find "$OUT/shots" -maxdepth 1 -name '*.ppm' -newer "$OUT/.keep" -exec mv {} "$d/" \; ; }
step "P2 holds LEFT 2 s";                echo "LEFT" > "$P2"; sleep 2; : > "$P2"; sleep 3
step "P2 walks after own menu";          walk "$P2" 3; sleep 1
step "P1 pings (L3)";                    T=$(date +%s.%N); press "$P1" L3 0.4; sleep 3; keep ping_p1 "$(echo "$T + 0.3" | bc)"
for i in 1 2 3; do step "after P1 ping $i"; sleep 1; done
sleep 6
step "P2 pings (L3)";                    T=$(date +%s.%N); press "$P2" L3 0.4; sleep 3; keep ping_p2 "$(echo "$T + 0.3" | bc)"
for i in 1 2 3; do step "after P2 ping $i"; sleep 1; done
kill "$PRUNE" 2>/dev/null
step "P1 holds LEFT 2 s";                echo "LEFT" > "$P1"; sleep 2; : > "$P1"; sleep 3
step "P2 walks at the end";              walk "$P2" 3; sleep 1
elif [ "${CASES:-pause}" = hurt ]; then
# shots every 3 frames alternate between the halves; the ones from the hit to 2.5 s after go to hurt_pN/ (and a sheet)
( while kill -0 "$TPID" 2>/dev/null; do touch -d '6 seconds ago' "$OUT/.prune"; find "$OUT/shots" -maxdepth 1 -name '*.ppm' ! -newer "$OUT/.prune" -delete 2>/dev/null; sleep 2; done ) &
PRUNE=$!
keep() { local d=$OUT/$1; mkdir -p "$d"; touch -d "@$2" "$OUT/.keep"; find "$OUT/shots" -maxdepth 1 -name '*.ppm' -newer "$OUT/.keep" -exec mv {} "$d/" \; ; }
step "baseline";                         sleep 3
step "P2 hit for 70%";                   T=$(date +%s.%N); echo "2 0.7" > "$OUT/hurt.txt"; sleep 2.5; keep hurt_p2 "$T"
sleep 8
step "P1 hit for 70%";                   T=$(date +%s.%N); echo "1 0.7" > "$OUT/hurt.txt"; sleep 2.5; keep hurt_p1 "$T"
sleep 4
kill "$PRUNE" 2>/dev/null
elif [ "${CASES:-pause}" = putback ]; then
# P1 jumps; while P1 has no ground, coop.c asks the leash put-back twice 500 ms apart and follows P2's z for 3 s
# ([coop] putback test: ... -> ok / FAIL under the map / FAIL launched). P2 first walks off a little.
step "P2 walks away";                    walk "$P2" 3; sleep 1
for i in 1 2 3 4 5 6; do
    step "P1 jumps ($i)";                press "$P1" CROSS 0.25; sleep 0.25; press "$P1" CROSS 0.4; sleep 3.6
done
step "P2 walks at the end";              walk "$P2" 3; sleep 1
elif [ "${CASES:-pause}" = power1 ]; then
# P1's power menu for comparison, then the ping buttons on P1 (P2 stays free)
step "P1 holds LEFT 2 s";                echo "LEFT" > "$P1"; sleep 2; : > "$P1"; sleep 3
step "P2 walks after P1's menu";         walk "$P2" 4; sleep 1
for b in L3 R3 SELECT L1 R1 L2 R2 TRIANGLE SQUARE; do
    step "P1 presses $b (ping?)";        press "$P1" "$b" 0.4; sleep 4
done
step "P2 presses L3";                    press "$P2" L3 0.4; sleep 4
step "P2 presses R3";                    press "$P2" R3 0.4; sleep 4
step "P2 holds LEFT 2 s";                echo "LEFT" > "$P2"; sleep 2; : > "$P2"; sleep 3
step "P2 walks after own menu";          walk "$P2" 5; sleep 1
elif [ "${CASES:-pause}" = power ]; then
# power menu (690 opens on bit 0x4 of the game's pad word, held [code 0x176E30]) and the ping (0x4000 / 0x200
# pressed [code 0x16356C]): which file-pad button is which is found here
step "baseline (P2 walks)";              walk "$P2" 4; sleep 1
for b in UP DOWN LEFT RIGHT L1 R1 L2 R2; do
    step "P2 holds $b 2 s";              echo "$b" > "$P2"; sleep 2; : > "$P2"; sleep 3
    step "P2 walks after $b";            walk "$P2" 4; sleep 1
done
for b in L3 R3; do
    step "P2 presses $b (ping?)";        press "$P2" "$b"; sleep 3
    step "P1 presses $b (ping?)";        press "$P1" "$b"; sleep 3
done
step "P2 walks at the end";              walk "$P2" 4; sleep 1
else
step "baseline (P2 walks)";              walk "$P2" 6; sleep 2
step "P2 START";                         press "$P2" START; sleep 4
step "P2 walks in own menu (stays)";     walk "$P2" 5; sleep 1
step "P2 CIRCLE (close)";                press "$P2" CIRCLE; sleep 4
step "P2 walks after closing";           walk "$P2" 6; sleep 2
step "P1 START (P2 walks meanwhile)";    press "$P1" START; sleep 1; walk "$P2" 6; sleep 1
step "P2 START while P1 menu open (both)"; press "$P2" START; sleep 6
step "P1 CIRCLE (close, world runs)";    press "$P1" CIRCLE; sleep 5
step "P2 walks at the end";              walk "$P2" 6; sleep 2
step "P2 SELECT (map)";                  press "$P2" SELECT; sleep 6
step "P2 close map";                     press "$P2" CIRCLE; sleep 5
step "P2 walks after map";               walk "$P2" 6; sleep 2
fi
step "end"
fs_stop
# per step: ticks, P2's travel, +2B4, the lines that matter, and the screen
python3 - "$LOG" "$STEPS" "$OUT/shots" <<'EOF'
import sys, re, os, glob, subprocess
log = open(sys.argv[1], errors="replace").read().splitlines()
steps = [l.split(" ", 2) for l in open(sys.argv[2]).read().splitlines() if l and l[0].isdigit()]
shots = sorted(glob.glob(os.path.join(sys.argv[3], "*.ppm")), key=os.path.getmtime)
for i, (t, ln, name) in enumerate(steps):
    a = int(ln); b = int(steps[i + 1][1]) if i + 1 < len(steps) else len(log)
    t0 = int(t); t1 = int(steps[i + 1][0]) if i + 1 < len(steps) else t0 + 10
    seg = log[a:b]
    ticks = [int(m.group(1)) for s in seg for m in [re.search(r"coop ticks/2s\] hero1 vf83 (\d+)", s)] if m]
    pos = [(float(m.group(1)), float(m.group(2))) for s in seg for m in [re.search(r"\[coop stats\].* clone \((-?\d+),(-?\d+)\)", s)] if m]
    pad = sorted({m.group(1) for s in seg for m in [re.search(r"clone \+2B4 (0x[0-9A-F]+)", s)] if m})
    moved = max((((x - pos[0][0]) ** 2 + (y - pos[0][1]) ** 2) ** 0.5 for x, y in pos), default=0.0) if pos else -1
    print(f"== {name}: hero1 ticks/2s {ticks} | P2 moved {moved:.0f} cm | P2 reads pad {','.join(pad) or '?'}")
    for s in seg:
        if re.search(r"p2powers|menu2:|menu trace|hud2: P2|focus:|P2 stuck|ping:|rumble|relax|put back|putback test|ping glow|fill2|hurt test|P2 down|P2 respawn|P2 file pad|both players|left the menus", s): print("   ", s[:240])
    pick = [p for p in shots if t0 + 2 <= os.path.getmtime(p) <= t1]
    if pick:
        png = os.path.join(os.path.dirname(sys.argv[3]), f"step{i:02d}.png")
        subprocess.run(["magick", pick[-1], "-resize", "1720x", png], check=False)
        print(f"    shot {png}")
for p in ([] if os.environ.get("KEEP_SHOTS") else shots): os.remove(p)
# the ping windows: one sheet per pulse, frame numbers under each shot (the halves alternate: compare neighbours)
for k in ("ping_p1", "ping_p2", "hurt_p2", "hurt_p1"):
    d = os.path.join(os.path.dirname(sys.argv[3]), k)
    ppm = sorted(glob.glob(os.path.join(d, "*.ppm")))
    if not ppm: continue
    sheet = os.path.join(os.path.dirname(sys.argv[3]), k + ".png")
    subprocess.run(["magick", "montage", *ppm[:16], "-resize", "430x", "-tile", "4x", "-geometry", "+2+2", "-title", k, "-label", "%t", sheet], check=False)
    for p in ppm: subprocess.run(["magick", p, "-resize", "860x", p[:-4] + ".png"], check=False); os.remove(p)
    print(f"{k}: {len(ppm)} shots, sheet {sheet}")
pb = [s for s in log if "putback test: episode" in s]
if pb: print(f"putback: {len(pb)} episodes, {sum('-> ok' in s for s in pb)} ok, {sum('FAIL' in s for s in pb)} FAIL")
EOF
if [ "${CASES:-pause}" = p2powers ]; then
# the save copy: P1's fields as the serializer writes them (func_0012591C: S+0x20 at file 0x4, the 96 flag words
# S+0x40 at 0x24 masked 0x27, the 15+1 loadout words S+0x1C0 at 0x1A4)
python3 - "$OUT/save_before" "$OUT/save" <<'EOF'
import sys, os, struct, glob, hashlib
def p1(d):
    k = struct.unpack('>fff', d[4:16]); f = struct.unpack('>96I', d[0x24:0x1A4]); lo = struct.unpack('>16i', d[0x1A4:0x1E4])
    return k, f, lo
for a in sorted(glob.glob(os.path.join(sys.argv[1], '*', 'STATE'))):
    b = os.path.join(sys.argv[2], os.path.relpath(a, sys.argv[1]))
    da, db = open(a, 'rb').read(), open(b, 'rb').read()
    ka, fa, la = p1(da); kb, fb, lb = p1(db)
    diff = [(i, fa[i], fb[i]) for i in range(96) if fa[i] != fb[i]]
    print(f"save {os.path.relpath(a, sys.argv[1])}: file {'unchanged' if da == db else 'REWRITTEN'} "
          f"(md5 {hashlib.md5(da).hexdigest()[:8]} -> {hashlib.md5(db).hexdigest()[:8]}) | karma {'same' if ka == kb else f'{ka} -> {kb}'} "
          f"| flags {'same' if not diff else 'DIFF ' + str(diff)} | loadout {'same' if la == lb else f'DIFF {la} -> {lb}'}")
EOF
fi
echo "log: $LOG"
