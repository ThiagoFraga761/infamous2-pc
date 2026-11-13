#!/usr/bin/env bash
# Local co-op UI test: loads a COPY of the newest save in split screen, waits for P2, then drives
# both pads by script (P1: PS3_PAD_FILE, P2: PS3RECOMP_COOP_P2_FILE) through the pause cases and
# reports, per step: whether the world kept running ([coop ticks/2s] hero1 vf83), how far P2's clone
# moved ([coop stats] clone), the pad P2's hero reads (+2B4; 0x00A065F0 = the null pad: its focus was
# taken), what menu2/hud2/focus said, and a PNG of the screen (PS3RECOMP_ENG_SHOT, top = P1, bottom = P2).
# Never alongside the player's game. Extra env (PS3RECOMP_COOP_PAUSE_HERO=p1, ...) passes through.
set -u
# Runs beside other agents' test instances (at most 3 games at once), never beside the player's game
# (work/play.sh), and holds the perf lock shared so FPS measurements wait for it (and it for them).
if pgrep -f "work/[p]lay.sh" >/dev/null; then echo "coop_ui_test: the player's game is running, not starting" >&2; exit 2; fi
if [ -z "${COOP_UI_LOCKED:-}" ]; then COOP_UI_LOCKED=1 exec flock -s /tmp/infamous-perf.lock "$0" "$@"; fi
while [ "$(pgrep -x MyGameRecomp | wc -l)" -ge 2 ]; do sleep 10; done   # at most 2 games on the machine, one per agent
WORK=/home/th/Documentos/ps3infamou/work
SRC=${SRC:-/home/th/Documentos/ps3infamou/gamedata/dev_hdd0/home/00000001/savedata}
OUT=$WORK/runs/coopui_${CASES:-pause}_$(date +%H%M%S)_$$; mkdir -p "$OUT/save" "$OUT/shots"
cp -a "$SRC/." "$OUT/save/"
P1=$OUT/p1.txt; P2=$OUT/p2.txt; : > "$P1"; : > "$P2"
LOG=$OUT/game.log; STEPS=$OUT/steps.txt; : > "$STEPS"
cd "$WORK/.."
PS3_SKIP_LAUNCHER=1 PS3_SAVEDATA_ROOT="$OUT/save" PS3_SYS_LANG=pt PS3_VERBOSE=0 SDL_NO_SIGNAL_HANDLERS=1 SDL_AUDIODRIVER=dummy \
PS3RECOMP_VK_GUEST_PROGRAMS=1 PS3RECOMP_VK_WINDOW=1 PS3RECOMP_ENG_FPSLOG=1 \
PS3RECOMP_ENG_SHOT="$OUT/shots" PS3RECOMP_ENG_SHOT_EVERY=${SHOT_EVERY:-400} \
PS3RECOMP_COOP_MODE=stream PS3RECOMP_COOP_VIEW2=1 PS3RECOMP_COOP_SPLIT=1 \
PS3_PAD_FILE="$P1" PS3RECOMP_COOP_P2_FILE="$P2" \
PAD_SCRIPT="45:0x4000,55:0x4000,65:0x4000,75:0x4000,85:0x4000" \
    timeout -k 5 ${TMAX:-480} "${BIN:-$WORK/port/build-vk/MyGameRecomp}" disc/PS3_GAME/USRDIR/EBOOT.elf > "$LOG" 2>&1 &
TPID=$!
step() { echo "$(date +%s) $(grep -c . "$LOG") $*" >> "$STEPS"; }
press() { echo "$2" > "$1"; sleep "${3:-0.3}"; : > "$1"; }
walk() { echo "LY=0" > "$1"; sleep "$2"; : > "$1"; }
# wait for P2's view (or give up)
for _ in $(seq 1 360); do grep -q "view2: start" "$LOG" && break; kill -0 $TPID 2>/dev/null || break; sleep 1; done
grep -q "view2: start" "$LOG" || { echo "no view2 start" >> "$STEPS"; wait $TPID; exit 1; }
sleep 12
if [ "${CASES:-pause}" = map ]; then
# P1's SELECT map (menu 703, a global pause before): P1's own now, P2 keeps playing; then P2's
step "P1 SELECT (map)";                  press "$P1" SELECT 0.4; sleep 4
step "P2 walks while P1 is in the map";  walk "$P2" 5; sleep 1
step "P1 CIRCLE (close map)";            press "$P1" CIRCLE 0.4; sleep 4
step "P1 SELECT again / SELECT closes?"; press "$P1" SELECT 0.4; sleep 3; press "$P1" SELECT 0.4; sleep 3
step "P2 walks at the end";              walk "$P2" 5; sleep 1
elif [ "${CASES:-pause}" = ping ]; then
# P2's power menu (LEFT held) and walk; then a ping by each player with shots 1 s apart (SHOT_EVERY odd: the
# shots alternate between the halves)
step "P2 holds LEFT 2 s";                echo "LEFT" > "$P2"; sleep 2; : > "$P2"; sleep 3
step "P2 walks after own menu";          walk "$P2" 3; sleep 1
step "P1 pings (L3)";                    press "$P1" L3 0.4; sleep 1
for i in 1 2 3 4 5 6; do step "after P1 ping $i"; sleep 1; done
sleep 6
step "P2 pings (L3)";                    press "$P2" L3 0.4; sleep 1
for i in 1 2 3 4 5 6; do step "after P2 ping $i"; sleep 1; done
step "P1 holds LEFT 2 s";                echo "LEFT" > "$P1"; sleep 2; : > "$P1"; sleep 3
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
kill "$(pgrep -P $TPID | head -1)" 2>/dev/null; wait $TPID 2>/dev/null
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
        if re.search(r"menu2:|menu trace|hud2: P2|focus:|P2 stuck|ping:|P2 down|P2 respawn|P2 file pad|both players|left the menus", s): print("   ", s[:240])
    pick = [p for p in shots if t0 + 2 <= os.path.getmtime(p) <= t1]
    if pick:
        png = os.path.join(os.path.dirname(sys.argv[3]), f"step{i:02d}.png")
        subprocess.run(["magick", pick[-1], "-resize", "1720x", png], check=False)
        print(f"    shot {png}")
for p in ([] if os.environ.get("KEEP_SHOTS") else shots): os.remove(p)
EOF
echo "log: $LOG"
