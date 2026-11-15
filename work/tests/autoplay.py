#!/usr/bin/env python3
"""Autoplay bot: plays the game for long sessions to find what no scripted test hits.

Drives P1 (PS3_PAD_FILE) and, in co-op, P2 (PS3RECOMP_COOP_P2_FILE) with a behaviour loop shaped like a
player (walk/run/camera, jumps, climbs, powers, melee, drain, power menu, sense, pause, map, plus stress
cases), reads the game log live to react (menus left open, P2 stuck, pushing against a wall) and records
failures: crash, hang, unexpected world pause, P2 stuck / pad focus lost, fps collapse, long freezes,
memory growth, the "Erro ao salvar" loop, guest null calls. Each failure gets a folder with the log tail,
the last screenshots and the inputs of the last 60 s (replayable with --replay). The session ends with
runs/autoplay_<time>/report.md.

Rules it keeps (the player may start playing at any time):
  - work/play.sh running -> no launch; a running session stops its game and writes the report.
  - at most 2 MyGameRecomp on the machine (waits), /tmp/infamous-perf.lock held shared for the session.
  - own save copy per launch; only the PIDs it started are ever signalled.

  tests/autoplay.py --mode solo --minutes 25
  tests/autoplay.py --mode coop --minutes 25 --seed 7
  tests/autoplay.py --mode coop --replay runs/autoplay_X/failures/003_p2_stuck/inputs.jsonl
"""
import argparse, fcntl, glob, json, math, os, random, re, shutil, signal, subprocess, sys, threading, time
from collections import Counter, deque

WORK = "/home/th/Documentos/ps3infamou/work"
ROOT = os.path.dirname(WORK)
# A fixed test save (work/runs/test_save, gitignored), not the player's live slot; fallback: the live one.
SAVE_SRC = os.path.join(ROOT, "work/runs/test_save")
if not os.path.isdir(SAVE_SRC):
    SAVE_SRC = os.path.join(ROOT, "gamedata/dev_hdd0/home/00000001/savedata")
BIN_DEFAULT = os.path.join(WORK, "port/build-vk/MyGameRecomp")
FAST_LIB = os.path.join(WORK, "tests/lib_fast_start.sh")
NULL_PAD = "0x00A065F0"

# ---------------------------------------------------------------------------------------------- guards

PLAY_SH = os.path.join(WORK, "play.sh")

def player_is_playing():
    """A shell running work/play.sh (as `bash work/play.sh`, `./play.sh` from work/, or exec'd), or a game
    without the test marker in its env. `pgrep -f work/play.sh` also matched any command line that only
    mentions the path (an editor, a grep from another agent) and ended a 2 h soak at 10 min (13/11)."""
    for d in os.listdir("/proc"):
        if not d.isdigit(): continue
        try:
            with open(f"/proc/{d}/cmdline", "rb") as f: argv = f.read().split(b"\0")
            name = os.path.basename(argv[0].decode(errors="replace"))
            if name == "MyGameRecomp":
                with open(f"/proc/{d}/environ", "rb") as f:
                    if b"\0PS3RECOMP_TEST_FAST=" not in b"\0" + f.read(): return True
                continue
            if name in ("bash", "sh", "dash", "zsh", "fish") and len(argv) > 1: script = argv[1]
            elif name == "play.sh": script = argv[0]
            else: continue
            script = script.decode(errors="replace")
            if not script.endswith("play.sh"): continue
            if os.path.realpath(os.path.join(os.readlink(f"/proc/{d}/cwd"), script)) == PLAY_SH: return True
        except (OSError, IndexError):
            continue
    return False

def games_running():
    r = subprocess.run(["pgrep", "-x", "MyGameRecomp"], stdout=subprocess.PIPE, text=True)
    return len(r.stdout.split())

# ---------------------------------------------------------------------------------------------- pads + trace

class Trace:
    """Every pad change, appended as JSON lines: t = seconds since the world was ready in this launch."""
    def __init__(self, path):
        self.f = open(path, "a", buffering=1)
        self.recent = deque()           # (wall, rec) for the 60 s window
        self.t0 = None                  # wall time of world ready
        self.log_lines = lambda: 0

    def add(self, player, text):
        now = time.time()
        rec = {"t": round(now - self.t0, 3) if self.t0 else None, "p": player, "pad": text, "ln": self.log_lines()}
        self.f.write(json.dumps(rec) + "\n")
        self.recent.append((now, rec))
        while self.recent and now - self.recent[0][0] > 75:
            self.recent.popleft()

    def last(self, seconds=60):
        now = time.time()
        recs = [dict(r) for w, r in self.recent if now - w <= seconds]
        # the pad state held at the window start, so the slice replays from a known state
        held = {}
        for w, r in self.recent:
            if now - w > seconds: held[r["p"]] = dict(r)
        out = list(held.values()) + recs
        ts = [r["t"] for r in out if r["t"] is not None]
        base = min(ts) if ts else 0
        for r in out:
            r["t_slice"] = round((r["t"] if r["t"] is not None else base) - base, 3)
        return out


class Pad:
    """One pad file; the game re-reads it on every poll. Written through rename so a poll never sees half."""
    def __init__(self, path, player, trace):
        self.path, self.player, self.trace = path, player, trace
        self.text = None
        self.buttons, self.lx, self.ly, self.rx, self.ry = set(), 128, 128, 128, 128
        self.write("")

    def write(self, text):
        if text == self.text: return
        tmp = self.path + ".tmp"
        with open(tmp, "w") as f: f.write(text + ("\n" if text else ""))
        os.replace(tmp, self.path)
        self.text = text
        self.trace.add(self.player, text)

    def set(self, buttons=(), lx=128, ly=128, rx=128, ry=128):
        self.buttons, self.lx, self.ly, self.rx, self.ry = set(buttons), int(lx), int(ly), int(rx), int(ry)
        parts = sorted(self.buttons)
        for k, v in (("LX", self.lx), ("LY", self.ly), ("RX", self.rx), ("RY", self.ry)):
            if v != 128: parts.append(f"{k}={max(0, min(255, v))}")
        self.write(" ".join(parts))

    def pushing(self):
        return abs(self.lx - 128) > 60 or abs(self.ly - 128) > 60

    def release(self): self.set()

# ---------------------------------------------------------------------------------------------- behaviours
# A behaviour is a generator of Step: what the pad holds and for how long. "menu" marks steps where the
# player is meant to be inside a menu (the detectors leave those alone).

class Step:
    __slots__ = ("buttons", "lx", "ly", "rx", "ry", "dur", "menu")
    def __init__(self, dur, buttons=(), lx=128, ly=128, rx=128, ry=128, menu=False):
        self.dur, self.buttons, self.lx, self.ly, self.rx, self.ry, self.menu = dur, buttons, lx, ly, rx, ry, menu

def stick(angle, mag=1.0):
    """angle 0 = forward (LY=0), clockwise."""
    return 128 + 127 * math.sin(angle) * mag, 128 - 128 * math.cos(angle) * mag

def tap(button, hold=0.12, gap=0.12, **kw):
    yield Step(hold, (button,), **kw)
    yield Step(gap, (), **{k: v for k, v in kw.items() if k in ("lx", "ly", "rx", "ry")})

class Brain:
    """The behaviour mix of one player. Weights shift a little per player so P1 and P2 do not mirror."""
    def __init__(self, rng, player, coop):
        self.rng, self.player, self.coop = rng, player, coop
        self.heading = rng.uniform(0, 2 * math.pi)
        self.counts = Counter()
        self.mix = [
            ("walk", 24), ("run_jump", 9), ("climb", 6), ("look", 5), ("shoot", 10), ("combo", 7),
            ("melee", 8), ("drain", 5), ("power_menu", 5), ("sense", 4), ("pause", 4), ("map", 3),
            ("idle", 4), ("dpad", 2), ("mash", 1), ("rapid_menu", 1),
        ]

    def pick(self):
        names, w = zip(*self.mix)
        name = self.rng.choices(names, w)[0]
        self.counts[name] += 1
        return name, getattr(self, "b_" + name)()

    def turn(self, by=None):
        self.heading = (self.heading + (by if by is not None else self.rng.uniform(-1.6, 1.6))) % (2 * math.pi)

    # -- movement
    def b_walk(self):
        r = self.rng
        self.turn()
        lx, ly = stick(self.heading, r.choice((1.0, 1.0, 0.6, 0.35)))
        total = r.uniform(2, 8); t = 0
        while t < total:
            seg = r.uniform(0.4, 1.5)
            cam = r.random() < 0.35
            rx = 128 + r.choice((-1, 1)) * r.randint(60, 127) if cam else 128
            ry = 128 + r.randint(-40, 40) if cam else 128
            yield Step(seg, (), lx, ly, rx, ry)
            if r.random() < 0.25: yield from tap("CROSS", lx=lx, ly=ly)
            t += seg

    def b_run_jump(self):
        r = self.rng
        self.turn(r.uniform(-0.6, 0.6))
        lx, ly = stick(self.heading)
        for _ in range(r.randint(3, 8)):
            yield Step(r.uniform(0.5, 1.4), (), lx, ly)
            yield Step(0.12, ("CROSS",), lx, ly)
            if r.random() < 0.4:   # double jump / glide-ish
                yield Step(0.25, (), lx, ly); yield Step(0.3 if r.random() < 0.5 else 1.2, ("CROSS",), lx, ly)

    def b_climb(self):
        r = self.rng
        lx, ly = stick(self.heading)
        t, total = 0, r.uniform(4, 9)
        while t < total:
            yield Step(1.1, (), lx, ly)
            yield Step(0.15, ("CROSS",), lx, ly)
            t += 1.25
        if r.random() < 0.5:   # let go / drop
            yield from tap("CIRCLE", lx=lx, ly=ly)

    def b_look(self):
        r = self.rng
        for _ in range(r.randint(1, 3)):
            yield Step(r.uniform(0.4, 1.5), (), 128, 128, 128 + r.choice((-1, 1)) * r.randint(70, 127), 128 + r.randint(-60, 60))

    def b_idle(self):
        yield Step(self.rng.uniform(1, 4))

    # -- powers
    def b_shoot(self):
        r = self.rng
        aim = r.random() < 0.6
        hold = ("L1",) if aim else ()
        rx = 128 + r.randint(-50, 50)
        if aim: yield Step(0.4, hold, 128, 128, rx)
        for _ in range(r.randint(4, 14)):
            yield Step(0.1, hold + ("R1",), 128, 128, rx)
            yield Step(r.uniform(0.1, 0.35), hold, 128, 128, rx)

    def b_combo(self):
        r = self.rng
        second = r.choice(("R1", "R2", "SQUARE", "TRIANGLE", "CROSS", "L2"))
        yield Step(r.uniform(0.3, 0.8), ("L1",))
        yield Step(r.choice((0.12, 0.12, 0.8)), ("L1", second))
        yield Step(r.uniform(0.3, 1.0), ("L1",))
        if r.random() < 0.5: yield from tap(r.choice(("R2", "TRIANGLE", "L2")))

    def b_melee(self):
        r = self.rng
        lx, ly = stick(self.heading, 0.7)
        for _ in range(r.randint(3, 7)):
            yield Step(0.1, ("SQUARE",), lx, ly)
            yield Step(r.uniform(0.15, 0.4), (), lx, ly)
        if r.random() < 0.3: yield from tap("TRIANGLE")

    def b_drain(self):
        r = self.rng
        yield Step(r.uniform(2, 4.5), (r.choice(("L1", "L1", "L2")),))

    def b_sense(self):
        r = self.rng
        yield from tap(r.choice(("L3", "L3", "R3")), hold=0.3)
        yield Step(r.uniform(0.5, 2))

    def b_power_menu(self):
        r = self.rng
        yield Step(r.uniform(0.6, 1.0), ("LEFT",), menu=True)
        a = r.uniform(0, 2 * math.pi); lx, ly = stick(a)
        yield Step(r.uniform(0.4, 1.6), ("LEFT",), lx, ly, menu=True)
        yield Step(0.6, menu=True)

    def b_dpad(self):
        r = self.rng
        for _ in range(r.randint(1, 3)):
            yield from tap(r.choice(("UP", "DOWN", "RIGHT")), hold=r.choice((0.15, 0.8)))

    # -- menus (never CROSS inside the pause menu: it would pick an entry such as quit)
    def b_pause(self):
        r = self.rng
        yield Step(0.3, ("START",), menu=True)
        yield Step(r.uniform(1, 4), menu=True)
        for _ in range(r.randint(0, 3)):
            yield Step(0.15, (r.choice(("UP", "DOWN")),), menu=True); yield Step(0.4, menu=True)
        yield Step(0.3, (r.choice(("CIRCLE", "CIRCLE", "START")),), menu=True)
        yield Step(1.5, menu=True)

    def b_map(self):
        r = self.rng
        yield Step(0.3, ("SELECT",), menu=True)
        yield Step(r.uniform(2, 6), menu=True)
        if r.random() < 0.4:   # pan the map a little
            yield Step(1.0, (), *stick(r.uniform(0, 6.28)), menu=True)
        yield Step(0.3, (r.choice(("CIRCLE", "SELECT")),), menu=True)
        yield Step(1.5, menu=True)

    # -- stress
    def b_mash(self):
        r = self.rng
        pool = ("CROSS", "SQUARE", "TRIANGLE", "CIRCLE", "R1", "R2", "L1", "L2", "L3", "R3", "UP", "DOWN", "RIGHT")
        t = 0
        while t < 3:
            d = r.uniform(0.05, 0.2)
            yield Step(d, tuple(r.sample(pool, r.randint(1, 3))), *stick(r.uniform(0, 6.28), r.random()),
                       128 + r.randint(-127, 127), 128 + r.randint(-127, 127))
            t += d

    def b_rapid_menu(self):
        r = self.rng
        button = r.choice(("START", "START", "SELECT"))
        for _ in range(r.choice((6, 8, 11))):   # odd and even counts: ends open or closed
            yield Step(0.1, (button,), menu=True)
            yield Step(r.uniform(0.1, 0.25), menu=True)
        yield Step(2.0, menu=True)
        yield Step(0.3, ("CIRCLE",), menu=True)   # the reactive layer closes whatever is still open
        yield Step(1.5, menu=True)

    # -- reactions (injected by the reactive layer)
    def r_turn_around(self):
        self.turn(math.pi + self.rng.uniform(-0.7, 0.7))
        lx, ly = stick(self.heading)
        yield Step(0.15, ("CROSS",), lx, ly)
        yield Step(2.5, (), lx, ly)

    def r_close_menu(self, use_start=False):
        yield Step(0.3, ("START" if use_start else "CIRCLE",), menu=True)
        yield Step(2.0, menu=True)


class Joint:
    """Actions that need both players at once (co-op only)."""
    WATER = (-69300, -6700)   # the river by the pier west of the spawn, where P2 drowned on 13/11 (z -411)

    def __init__(self, rng, b1, b2, profile="default"):
        self.rng, self.b1, self.b2 = rng, b1, b2
        self.counts = Counter()
        self.state = None          # the launch's GameState (P2's position and camera), set per launch
        self.profile = profile

    def pick(self):
        names = ("both_pause", "apart", "p2_far", "menus_cross", "both_fight", "p2_risk", "same_time_start", "p2_water", "map_fight")
        w = (3, 3, 2, 3, 3, 2, 2, 0, 0) if self.profile == "default" else (2, 1, 1, 2, 6, 2, 1, 5, 4)
        name = self.rng.choices(names, w)[0]
        self.counts[name] += 1
        g1, g2 = getattr(self, "j_" + name)()
        return name, g1, g2

    def j_both_pause(self):
        r = self.rng
        wait = r.uniform(3, 7); first = r.choice((1, 2))
        def one(lead):
            if not lead: yield Step(r.uniform(0.2, 1.5), menu=True)
            yield Step(0.3, ("START",), menu=True); yield Step(wait, menu=True)
            yield Step(0.3, ("CIRCLE",), menu=True); yield Step(2, menu=True)
        return one(first == 1), one(first == 2)

    def j_same_time_start(self):
        def one():
            yield Step(0.3, ("START",), menu=True); yield Step(0.2, menu=True)
            yield Step(0.3, ("START",), menu=True); yield Step(3, menu=True)
        return one(), one()

    def j_apart(self):
        r = self.rng
        a = r.uniform(0, 6.28); dur = r.uniform(30, 80)
        def run(angle):
            lx, ly = stick(angle); t = 0
            while t < dur:
                seg = r.uniform(1, 3)
                yield Step(seg, (), lx, ly)
                yield Step(0.12, ("CROSS",), lx, ly); t += seg + 0.12
        self.b1.heading, self.b2.heading = a, a + math.pi
        return run(a), run(a + math.pi)

    def j_p2_far(self):
        r = self.rng
        a = r.uniform(0, 6.28); dur = r.uniform(40, 90)
        def p2():
            lx, ly = stick(a); t = 0
            while t < dur:
                yield Step(1.5, (), lx, ly); yield Step(0.12, ("CROSS",), lx, ly); t += 1.62
        def p1():
            t = 0
            while t < dur:
                name, g = self.b1.pick()
                if name in ("pause", "map", "rapid_menu", "power_menu"): continue
                for s in g: t += s.dur; yield s
        return p1(), p2()

    def j_menus_cross(self):
        r = self.rng
        opts = ("b_power_menu", "b_map", "b_pause")
        return getattr(self.b1, r.choice(opts))(), getattr(self.b2, r.choice(opts))()

    def j_both_fight(self):
        return self.b1.b_shoot(), self.b2.b_combo()

    def j_map_fight(self):
        """P1 opens and closes the map again and again while P2 fights (the 13/11 hang came right after a map close)."""
        r = self.rng
        def p1():
            for _ in range(r.randint(3, 6)):
                yield Step(0.3, ("SELECT",), menu=True); yield Step(r.uniform(0.8, 4), menu=True)
                yield Step(0.3, (r.choice(("SELECT", "CIRCLE")),), menu=True); yield Step(r.uniform(0.5, 2.5), menu=True)
        def p2():
            for _ in range(4):
                yield from self.b2.b_melee(); yield from self.b2.b_shoot()
        return p1(), p2()

    def j_p2_water(self):
        """P2 steered into the river by the pier, from its own camera (view2 eye -> clone gives the camera's
        forward); the sign of the stick's turn is learned from whether the distance drops. Then it stays in
        the water until it goes down. P1 shoots meanwhile."""
        r = self.rng
        tx, ty = self.WATER
        def p2():
            sign, t0, check = 1.0, time.time(), None
            while time.time() - t0 < 150:
                v = self.state.v2 if self.state else None
                if not v:
                    yield Step(1.0, (), *stick(0)); continue
                _, ex, ey, cx, cy, cz = v
                dist = math.hypot(tx - cx, ty - cy)
                if cz < -150 or dist < 400:      # in the water (or on its edge): keep walking in
                    for _ in range(8): yield Step(1.0, (), *stick(0)); yield Step(0.12, ("CROSS",), *stick(0))
                    return
                fx, fy = cx - ex, cy - ey
                dx, dy = tx - cx, ty - cy
                ang = math.atan2(fx * dy - fy * dx, fx * dx + fy * dy) * sign
                if check is None: check = (time.time(), dist, cx, cy)
                elif time.time() - check[0] > 6:
                    moved = math.hypot(cx - check[2], cy - check[3])
                    if moved > 400 and dist > check[1] + 300:
                        sign = -sign                 # running, but away from it: the other handedness
                    elif moved < 300:                # blocked: climb over it, then go round
                        lx, ly = stick(-ang)
                        for _ in range(4): yield Step(0.7, (), lx, ly); yield Step(0.15, ("CROSS",), lx, ly)
                        yield Step(r.uniform(1.5, 3), (), *stick(-ang + r.choice((-1.2, 1.2))))
                    check = (time.time(), dist, cx, cy)
                lx, ly = stick(-ang)
                yield Step(0.9, (), lx, ly)
                if r.random() < 0.3: yield Step(0.12, ("CROSS",), lx, ly)
        def p1():
            t0 = time.time()
            while time.time() - t0 < 60:
                yield from self.b1.b_shoot(); yield Step(r.uniform(0.5, 2))
        return p1(), p2()

    def j_p2_risk(self):
        """P2 away from P1 into whatever is around, fighting all the way: the best chance of a P2 down."""
        r = self.rng
        a = r.uniform(0, 6.28)
        def p2():
            lx, ly = stick(a)
            for _ in range(r.randint(8, 16)):
                yield Step(1.2, (), lx, ly)
                yield from self.b2.b_shoot()
                yield from self.b2.b_melee()
        return self.b1.b_idle(), p2()

# ---------------------------------------------------------------------------------------------- log watch

R = {
    "fps": re.compile(r"\[rsx fps\] ([\d.]+) fps \((\d+) frames in 10s: (\d+) world, (\d+) light\)"),
    "ft": re.compile(r"\[frametime\] (\d+) frames: p50 ([\d.]+) ms, p99 ([\d.]+) ms, worst ([\d.]+) ms"),
    "ticks": re.compile(r"\[coop ticks/2s\] hero1 vf83 (\d+) .*?clone vf83 (\d+) .*?pad1 (-?[\d.]+),(-?[\d.]+) \| clone \+2B4 (0x[0-9A-F]+)"),
    "stats": re.compile(r"\[coop stats\].* clone \((-?\d+),(-?\d+)\)"),
    "v2eye": re.compile(r"\[coop\] view2 eye \((-?\d+),(-?\d+),(-?\d+)\) clone \((-?\d+),(-?\d+),(-?\d+)\)"),
    "split": re.compile(r"\[coop\] split: frames/5s P1 (\d+) P2 (\d+).*v1 eye \((-?\d+),(-?\d+),(-?\d+)\)"),
    "mem": re.compile(r"\[mem\] rss (\d+) MB"),
    "hitch": re.compile(r"\[vk hitch\] ([\d.]+) ms"),
    "m_open": re.compile(r"menu2: P([12]) opened menu (\d+)"),
    "m_open2": re.compile(r"pausing CMenu (\d+) 0x[0-9A-F]+ opened outside menu2 (?:with|by) P([12])\b"),
    "p2map": re.compile(r"P2's SELECT: map (\d+) opened for P2"),
    "guard": re.compile(r"\[coop\] (relax 0x00254ACC .*: cut|rumble pattern .* would loop forever: ended)"),
    "m_close": re.compile(r"menu2: menu (\d+) 0x[0-9A-F]+ of P([12]) closed"),
    "null": re.compile(r"\[null-call\]|\[null-read\]|bctr to NULL|unresolved indirect call"),
}

class GameState:
    def __init__(self):
        self.lock = threading.Lock()
        self.lines = deque(maxlen=4000)
        self.n = 0
        self.last_line = time.time()
        self.hero = self.world = self.view2 = False
        self.fps = []            # (wall, fps, world, light)
        self.ft = []             # (wall, p50, p99, worst)
        self.ticks = deque(maxlen=50)   # (wall, hero1, clone, sx, sy, b2b4)
        self.p2pos = deque(maxlen=200)  # (wall, x, y, z)
        self.p1eye = deque(maxlen=100)  # (wall, x, y, z)
        self.v2 = None                  # (wall, eye x, eye y, clone x, clone y, clone z): P2's camera and body
        self.guards = []                # (wall, line number, kind, line)
        self.mem = []            # (wall, MB)
        self.hitches = []        # (wall, ms)
        self.menus = {1: {}, 2: {}}     # player -> {menu id: opened wall}
        self.unowned = {}               # menu id -> opened wall: "owner unclear, left to the game"
        self.menu2_pause = False
        self.events = Counter()
        self.event_lines = deque(maxlen=400)   # (wall, kind, line)
        self.save_err = deque(maxlen=500)
        self.null_calls = deque(maxlen=500)

    def feed(self, line):
        now = time.time()
        with self.lock:
            self.n += 1; self.last_line = now; self.lines.append(line)
            if not self.hero and "CHero ctor this=" in line: self.hero = True
            if not self.world and re.search(r"frames in 10s: [1-9]\d* world", line): self.world = True
            if "view2: start" in line: self.view2 = True
            m = R["fps"].search(line)
            if m: self.fps.append((now, float(m.group(1)), int(m.group(3)), int(m.group(4)))); return
            m = R["ft"].search(line)
            if m: self.ft.append((now, float(m.group(2)), float(m.group(3)), float(m.group(4)))); return
            m = R["ticks"].search(line)
            if m: self.ticks.append((now, int(m.group(1)), int(m.group(2)), float(m.group(3)), float(m.group(4)), m.group(5))); return
            m = R["v2eye"].search(line)
            if m:
                g = [int(v) for v in m.groups()]
                self.p2pos.append((now, g[3], g[4], g[5])); self.v2 = (now, g[0], g[1], g[3], g[4], g[5])
                if g[5] < -150: self._ev("p2_below_ground_or_water", line)
                return
            m = R["stats"].search(line)
            if m:
                x, y = int(m.group(1)), int(m.group(2))
                if (x, y) != (0, 0): self.p2pos.append((now, x, y, None))
                return
            m = R["split"].search(line)
            if m: self.p1eye.append((now, int(m.group(3)), int(m.group(4)), int(m.group(5)))); return
            m = R["mem"].search(line)
            if m: self.mem.append((now, int(m.group(1)))); return
            m = R["hitch"].search(line)
            if m:
                ms = float(m.group(1))
                if ms >= 250: self.hitches.append((now, ms))
                return
            m = R["m_open"].search(line)
            if m: self.menus[int(m.group(1))][m.group(2)] = now; self._ev("menu_open", line); return
            m = R["m_open2"].search(line)
            if m: self.menus[int(m.group(2))][m.group(1)] = now; self._ev("menu_open", line); return
            mt = re.search(r"menu trace: - CMenu (\d+) ", line)
            if mt: self.unowned.pop(mt.group(1), None); return
            m = R["p2map"].search(line)
            if m: self.menus[2][m.group(1)] = now; self._ev("p2_map_open", line); return
            m = R["guard"].search(line)
            if m:
                kind = "guard_relax_cut" if m.group(1).startswith("relax") else "guard_rumble_ended"
                self.guards.append((now, self.n, kind, line)); self._ev(kind, line); return
            if "owner unclear, left to the game" in line:
                mu = re.search(r"pausing CMenu (\d+)", line)
                if mu: self.unowned[mu.group(1)] = now
                self._ev("menu_owner_unclear", line)
            m = R["m_close"].search(line)
            if m:   # one CMenu per id: a close ends it for both (P2 may have "joined" P1's open map)
                for pl in (1, 2): self.menus[pl].pop(m.group(1), None)
                self.unowned.pop(m.group(1), None)
                self._ev("menu_close", line); return
            if "world and sound paused" in line: self.menu2_pause = True; self._ev("both_pause", line); return
            if "world and sound run again" in line: self.menu2_pause = False; return
            if "Erro ao salvar" in line: self.save_err.append(now); self._ev("save_error_dialog", line); return
            if R["null"].search(line): self.null_calls.append(now); self._ev("guest_null_call", line); return
            for key, kind in (("[coop] P2 stuck:", "game_p2_unstick"), ("[coop] P2 down", "p2_down"),
                              ("P2 respawned", "p2_respawn"), ("CHero ctor again", "hero_ctor_again"),
                              ("teardown (new world)", "coop_teardown"), ("no swapchain image within", "swapchain_timeout"),
                              ("[DIALOG]", "dialog"), ("focus: pad", "focus_sweep"), ("SAVE complete", "save_ok")):
                if key in line: self._ev(kind, line); return

    def _ev(self, kind, line):
        self.events[kind] += 1
        self.event_lines.append((time.time(), kind, line[:300]))

    def open_menus(self, player):
        with self.lock: return dict(self.menus[player])


def follow(path, state, stop):
    while not os.path.exists(path) and not stop.is_set(): time.sleep(0.2)
    with open(path, "rb") as f:
        buf = b""
        while not stop.is_set():
            chunk = f.read(1 << 16)
            if not chunk:
                time.sleep(0.1); continue
            buf += chunk
            *lines, buf = buf.split(b"\n")
            for l in lines: state.feed(l.decode("utf-8", "replace"))

# ---------------------------------------------------------------------------------------------- screenshots

def ppm_small(path, step=16):
    """The PPM subsampled to a grey grid (numpy optional: no numpy -> None, the shot detector is off)."""
    try:
        import numpy as np
        with open(path, "rb") as f:
            head = b""
            while head.count(b"\n") < 3: head += f.read(1)
            magic, wh, mx = head.split(b"\n")[:3]
            w, h = map(int, wh.split())
            data = np.frombuffer(f.read(w * h * 3), dtype=np.uint8)
        if data.size != w * h * 3: return None
        img = data.reshape(h, w, 3)[::step, ::step].mean(axis=2)
        return img
    except Exception:
        return None

# ---------------------------------------------------------------------------------------------- one launch

class Launch:
    def __init__(self, sess, idx):
        self.sess, self.idx = sess, idx
        self.dir = os.path.join(sess.out, f"launch_{idx:02d}")
        os.makedirs(os.path.join(self.dir, "shots"), exist_ok=True)
        os.makedirs(os.path.join(self.dir, "save"), exist_ok=True)
        os.makedirs(os.path.join(self.dir, "stalls"), exist_ok=True)   # the stall watch writes its eu-stack here
        shutil.copytree(SAVE_SRC, os.path.join(self.dir, "save"), dirs_exist_ok=True)
        self.log = os.path.join(self.dir, "game.log")
        self.pad1_path = os.path.join(self.dir, "p1.txt"); self.pad2_path = os.path.join(self.dir, "p2.txt")
        for p in (self.pad1_path, self.pad2_path): open(p, "w").close()
        self.state = GameState()
        self.stop_ev = threading.Event()
        self.proc = None; self.stopping = False
        self.t_launch = None; self.t_world = None

    def env(self):
        env = dict(os.environ)
        env.update(FS_OUT=self.dir, FS_PAD1=self.pad1_path, FS_PAD2=self.pad2_path,
                   PS3RECOMP_FPS_LIMIT=os.environ.get("PS3RECOMP_FPS_LIMIT", "60"))   # the player's cap, not the loader's 0
        # lib_fast_start.sh's fs_env is the shared test env; take its exports as they are
        r = subprocess.run(["bash", "-c", f'. "{FAST_LIB}" && fs_env && env -0'], env=env, stdout=subprocess.PIPE, check=True)
        for kv in r.stdout.split(b"\0"):
            if b"=" in kv:
                k, v = kv.split(b"=", 1); env[k.decode()] = v.decode(errors="replace")
        env.update({
            "PS3RECOMP_ENG_SHOT": os.path.join(self.dir, "shots"),
            "PS3RECOMP_ENG_SHOT_EVERY": str(self.sess.args.shot_every),
            "PS3RECOMP_FTLOG": "1",
            "PS3_STALL_MS": "2500", "PS3_STALL_DIR": os.path.join(self.dir, "stalls"),
            "PS3_FREEZE_DIR": os.path.join(self.dir, "freezes"), "PS3_FREEZE_LOG": self.log,
        })
        if self.sess.args.mode == "coop":
            env.update(PS3RECOMP_COOP_MODE="stream", PS3RECOMP_COOP_VIEW2="1", PS3RECOMP_COOP_SPLIT="1")
        else:
            for k in [k for k in env if k.startswith("PS3RECOMP_COOP_") and k != "PS3RECOMP_COOP_P2_FILE"]: env.pop(k)
            env.pop("PS3RECOMP_COOP_P2_FILE", None)
        for kv in self.sess.args.env:
            k, v = kv.split("=", 1); env[k] = v
        return env

    def start(self):
        env = self.env()
        with open(os.path.join(self.dir, "env.txt"), "w") as f:
            for k in sorted(env):
                if k.startswith(("PS3", "SDL_", "MESA_")): f.write(f"{k}={env[k]}\n")
        logf = open(self.log, "wb")
        tmax = int(self.sess.args.minutes * 60 + 900)
        self.proc = subprocess.Popen(["timeout", "-k", "10", str(tmax), self.sess.args.bin, "disc/PS3_GAME/USRDIR/EBOOT.elf"],
                                     cwd=ROOT, env=env, stdout=logf, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
        logf.close()
        self.t_launch = time.time()
        self.thread = threading.Thread(target=follow, args=(self.log, self.state, self.stop_ev), daemon=True)
        self.thread.start()

    def game_pid(self):
        try:
            with open(f"/proc/{self.proc.pid}/task/{self.proc.pid}/children") as f:
                kids = f.read().split()
            return int(kids[0]) if kids else None
        except OSError:
            return None

    def alive(self):
        return self.proc is not None and self.proc.poll() is None

    def rss_mb(self):
        pid = self.game_pid()
        try:
            with open(f"/proc/{pid}/status") as f:
                for l in f:
                    if l.startswith("VmRSS:"): return int(l.split()[1]) // 1024
        except (OSError, TypeError):
            return None

    def stop(self):
        self.stopping = True
        if self.alive():
            gp = self.game_pid()
            try: os.kill(self.proc.pid, signal.SIGTERM)    # timeout forwards it to the game
            except ProcessLookupError: pass
            try: self.proc.wait(20)
            except subprocess.TimeoutExpired:
                for pid in (gp, self.proc.pid):
                    if pid:
                        try: os.kill(pid, signal.SIGKILL)
                        except ProcessLookupError: pass
                self.proc.wait(10)
        time.sleep(0.5)
        self.stop_ev.set()

# ---------------------------------------------------------------------------------------------- session

class Session:
    def __init__(self, args):
        self.args = args
        stamp = time.strftime("%Y%m%d_%H%M%S")
        self.out = os.path.abspath(args.out or os.path.join(WORK, "runs", f"autoplay_{args.mode}_{stamp}"))
        os.makedirs(os.path.join(self.out, "failures"), exist_ok=True)
        self.rng = random.Random(args.seed)
        self.trace = Trace(os.path.join(self.out, "trace.jsonl"))
        self.failures = []            # dicts
        self.last_fail = {}           # type -> wall
        self.launches = []
        self.reactions = Counter()
        self.ended_by = "time"
        self.t_start = time.time()
        self.play_s = 0.0
        self.fps_all, self.ft_all, self.mem_all, self.rss_all = [], [], [], []
        self.events_all = Counter()
        self.joint_counts = Counter()
        self.log = open(os.path.join(self.out, "bot.log"), "a", buffering=1)

    def say(self, *a):
        msg = time.strftime("%H:%M:%S ") + " ".join(str(x) for x in a)
        print(msg, flush=True); self.log.write(msg + "\n")

    # -- failures
    def fail(self, launch, kind, detail, cooldown=90, extra_files=()):
        now = time.time()
        if now - self.last_fail.get(kind, 0) < cooldown:
            for f in self.failures[::-1]:
                if f["type"] == kind: f["repeats"] += 1; break
            return
        self.last_fail[kind] = now
        n = len(self.failures) + 1
        d = os.path.join(self.out, "failures", f"{n:03d}_{kind}")
        os.makedirs(d, exist_ok=True)
        with launch.state.lock: tail = list(launch.state.lines)[-500:]; ln = launch.state.n
        with open(os.path.join(d, "log_tail.txt"), "w") as f: f.write("\n".join(tail) + "\n")
        with open(os.path.join(d, "inputs.jsonl"), "w") as f:
            for r in self.trace.last(60): f.write(json.dumps(r) + "\n")
        shots = sorted(glob.glob(os.path.join(launch.dir, "shots", "*.ppm")), key=os.path.getmtime)[-4:]
        pngs = []
        for s in shots:
            p = os.path.join(d, os.path.basename(s)[:-4] + ".png")
            subprocess.run(["magick", s, "-resize", "1280x", p], check=False, stderr=subprocess.DEVNULL)
            if os.path.exists(p): pngs.append(os.path.relpath(p, self.out))
        for src in extra_files:
            if os.path.exists(src): shutil.copy(src, d)
        t_game = round(now - launch.t_world, 1) if launch.t_world else None
        rec = {"n": n, "type": kind, "detail": detail, "launch": launch.idx, "t_session": round(now - self.t_start, 1),
               "t_since_world": t_game, "log_line": ln, "dir": os.path.relpath(d, self.out), "shots": pngs, "repeats": 0}
        with open(os.path.join(d, "info.json"), "w") as f: json.dump(rec, f, indent=1)
        self.failures.append(rec)
        self.say(f"FAILURE {kind}: {detail} -> {d}")

    # -- run
    def run(self):
        lockf = open("/tmp/infamous-perf.lock", "a")
        self.say("waiting for the shared perf lock")
        fcntl.flock(lockf, fcntl.LOCK_SH)
        self.t_start = time.time()   # the session starts with the lock, not with the wait for it
        deadline = self.t_start + self.args.minutes * 60
        try:
            while time.time() < deadline and self.ended_by == "time":
                if len(self.launches) > self.args.max_launches:
                    self.say("too many relaunches, stopping"); self.ended_by = "relaunch limit"; break
                if player_is_playing():
                    self.ended_by = "player started play.sh"; break
                while games_running() >= 2:
                    if player_is_playing(): self.ended_by = "player started play.sh"; break
                    self.say("2 games on the machine, waiting"); time.sleep(10)
                if self.ended_by != "time": break
                if self.launches and deadline - time.time() < 180: break   # not worth another boot
                self.one_launch(deadline)
        finally:
            fcntl.flock(lockf, fcntl.LOCK_UN)
            self.report()

    def one_launch(self, deadline):
        L = Launch(self, len(self.launches) + 1)
        self.launches.append(L)
        self.trace.t0 = None
        self.trace.log_lines = lambda: L.state.n
        self.say(f"launch {L.idx}: {L.dir}")
        L.start()
        pads = {1: Pad(L.pad1_path, 1, self.trace)}
        if self.args.mode == "coop": pads[2] = Pad(L.pad2_path, 2, self.trace)
        try:
            if not self.wait_world(L, pads): return
            L.t_world = time.time(); self.trace.t0 = L.t_world
            self.trace.add(0, f"# world ready, launch {L.idx}")
            if self.args.replay: self.replay(L, pads, deadline)
            else: self.play(L, pads, deadline)
        finally:
            if getattr(self, "mon", None) and self.mon.L is L:
                try: self.mon.flush_context()
                except OSError: pass
            for p in pads.values(): p.release()
            if L.t_world: self.play_s += time.time() - L.t_world
            L.stop()
            self.collect(L)

    def wait_world(self, L, pads):
        t0 = time.time(); pressed = 0
        while time.time() - t0 < 300:
            if player_is_playing(): self.ended_by = "player started play.sh"; return False
            if not L.alive():
                self.crash(L, "the game ended before the world was up"); return False
            st = L.state
            if self.args.mode != "coop":
                # no co-op hooks in solo, so no "CHero ctor" line: two 10 s samples drawing the world instead
                with st.lock: last = st.fps[-2:]
                if len(last) == 2 and all(f[2] >= 100 for f in last): time.sleep(3); return True
            elif st.hero and st.world and st.view2: time.sleep(8); return True
            el = time.time() - t0
            if el > 45 and not st.world and int(el) % 3 == 0 and int(el) != pressed:
                pressed = int(el); pads[1].set(("CROSS",)); time.sleep(0.3); pads[1].release()
            time.sleep(0.5)
        self.fail(L, "boot_timeout", f"no world{' / view2' if self.args.mode == 'coop' else ''} after 300 s")
        return False

    def crash(self, L, why):
        rc = L.proc.poll()
        crash = L.log + ".crash.txt"
        head = ""
        if os.path.exists(crash):
            with open(crash, errors="replace") as f: head = " | ".join(f.read(1200).splitlines()[:4])
        sig = f"exit {rc}" + (f" (signal {rc - 128})" if rc and rc > 128 else "")
        self.fail(L, "crash", f"{why}: {sig}; {head or 'no crash report'}", cooldown=0,
                  extra_files=(crash, crash + ".state"))

    # -- the behaviour loop
    def play(self, L, pads, deadline):
        coop = self.args.mode == "coop"
        brains = {1: Brain(self.rng, 1, coop)}
        if coop: brains[2] = Brain(self.rng, 2, coop)
        self.brains = brains
        if self.args.profile == "stress":   # P1 map open/close often (findings 3 and 6)
            brains[1].mix = [(n, w * 3 if n == "map" else w) for n, w in brains[1].mix]
        joint = Joint(self.rng, brains[1], brains.get(2), self.args.profile) if coop else None
        if joint: joint.state = L.state
        gens = {p: None for p in pads}; until = {p: 0.0 for p in pads}
        inmenu = {p: False for p in pads}; menu_left = {p: 0.0 for p in pads}
        next_joint = time.time() + self.rng.uniform(40, 90)
        mon = self.mon = Monitor(self, L, pads, inmenu, menu_left)
        while time.time() < deadline:
            now = time.time()
            if player_is_playing(): self.ended_by = "player started play.sh"; return
            if not L.alive(): self.crash(L, "the game process is gone"); return
            verdict = mon.check()
            if verdict == "restart": return
            # reactions replace a player's current behaviour
            for p, (name, g) in mon.take_reactions().items():
                gens[p] = g; until[p] = 0; self.reactions[name] += 1
            if joint and now >= next_joint and all(not inmenu[p] for p in pads):
                name, g1, g2 = joint.pick(); self.joint_counts[name] += 1
                self.say(f"joint: {name}")
                gens[1], gens[2] = g1, g2; until[1] = until[2] = 0
                next_joint = now + (self.rng.uniform(35, 90) if self.args.profile == "stress" else self.rng.uniform(60, 160))
                if name == "p2_water": next_joint = now + 160   # the walk to the river takes up to 150 s
            for p, pad in pads.items():
                if now < until[p]: continue
                step = None
                while step is None:
                    if gens[p] is None: _, gens[p] = brains[p].pick()
                    try: step = next(gens[p])
                    except StopIteration: gens[p] = None
                pad.set(step.buttons, step.lx, step.ly, step.rx, step.ry)
                if inmenu[p] and not step.menu: menu_left[p] = now
                inmenu[p] = step.menu
                until[p] = now + step.dur
            time.sleep(0.03)

    def replay(self, L, pads, deadline):
        recs = [json.loads(l) for l in open(self.args.replay) if l.strip()]
        key = "t_slice" if any("t_slice" in r for r in recs) else "t"
        recs = [r for r in recs if r.get(key) is not None and r["p"] in pads]
        self.say(f"replay: {len(recs)} pad changes over {recs[-1][key] if recs else 0:.0f} s")
        mon = Monitor(self, L, pads, {p: False for p in pads}, {p: 0.0 for p in pads})
        t0 = time.time()
        for r in recs:
            while time.time() - t0 < r[key]:
                if not L.alive(): self.crash(L, "the game process is gone (replay)"); return
                if player_is_playing(): self.ended_by = "player started play.sh"; return
                if mon.check() == "restart": return
                time.sleep(0.01)
            pads[r["p"]].write(r["pad"])
        for p in pads.values(): p.release()   # the trace ends here: nothing stays held while the end is watched
        end = time.time() + 30
        while time.time() < min(end, deadline) and L.alive():
            if mon.check() == "restart": return
            time.sleep(0.5)
        self.ended_by = "replay done"

    def collect(self, L):
        st = L.state
        w = L.t_world or 1e18
        self.fps_all += [(t - self.t_start, f, wd, lt) for t, f, wd, lt in st.fps if t > w + 20]
        self.ft_all += [x for x in st.ft if x[0] > w + 20]
        self.mem_all += [(L.idx, round(t - self.t_start), mb) for t, mb in st.mem]
        self.events_all.update(st.events)
        for p in glob.glob(os.path.join(L.dir, "shots", "*.ppm")): os.remove(p)

    # -- report
    def report(self):
        dur = time.time() - self.t_start
        by = Counter(f["type"] for f in self.failures)
        lines = [f"# Autoplay — {self.args.mode} — {time.strftime('%Y-%m-%d %H:%M', time.localtime(self.t_start))}", "",
                 f"- duração: {dur / 60:.1f} min de sessão, {self.play_s / 60:.1f} min com o mundo rodando",
                 f"- execuções do jogo: {len(self.launches)} (seed {self.args.seed}, perfil {self.args.profile}, fim: {self.ended_by})",
                 f"- env extra: {' '.join(self.args.env) or '—'}",
                 f"- binário: `{self.args.bin}` ({time.strftime('%d/%m %H:%M', time.localtime(os.path.getmtime(self.args.bin)))})",
                 f"- trace de entradas: `trace.jsonl`; replay: `tests/autoplay.py --mode {self.args.mode} --replay <arquivo>`", "",
                 "## Falhas", ""]
        if not self.failures: lines.append("Nenhuma.")
        else:
            lines += ["| tipo | ocorrências |", "|---|---|"] + [f"| {k} | {v} |" for k, v in by.most_common()]
            lines += ["", "| # | tipo | exec. | t (s desde o mundo) | detalhe | evidência |", "|---|---|---|---|---|---|"]
            for f in self.failures:
                rep = f" (+{f['repeats']} repetições)" if f["repeats"] else ""
                lines.append(f"| {f['n']} | {f['type']} | {f['launch']} | {f['t_since_world']} | {f['detail'][:220].replace('|', '/')}{rep} | `{f['dir']}` |")
        crashes = [f for f in self.failures if f["type"] == "crash"]
        lines += ["", "## Crashes", ""] + ([f"- exec. {f['launch']}: {f['detail'][:400]}" for f in crashes] or ["Nenhum."])
        lines += ["", "## FPS (amostras de 10 s com o mundo rodando, fora dos primeiros 20 s)", ""]
        fs = sorted(f for _, f, wd, lt in self.fps_all if wd > 0)
        if fs:
            q = lambda p: fs[min(len(fs) - 1, int(p * len(fs)))]
            lines.append(f"{len(fs)} amostras: p5 {q(.05):.1f}, p50 {q(.5):.1f}, p95 {q(.95):.1f}, mín {fs[0]:.1f}, máx {fs[-1]:.1f}")
            lines += ["", "| faixa | amostras |", "|---|---|"]
            for lo, hi in ((0, 20), (20, 30), (30, 45), (45, 55), (55, 65), (65, 1e9)):
                n = sum(lo <= f < hi for f in fs)
                lines.append(f"| {lo}–{hi if hi < 1e9 else '∞'} | {n} ({100 * n / len(fs):.0f}%) |")
        if self.ft_all:
            worst = sorted(x[3] for x in self.ft_all)
            p99 = sorted(x[2] for x in self.ft_all)
            lines += ["", f"frametime: p99 mediano {p99[len(p99) // 2]:.1f} ms, pior p99 {p99[-1]:.1f} ms, pior quadro {worst[-1]:.0f} ms"]
        lines += ["", "## Memória (`[mem] rss`, por minuto)", ""]
        if self.mem_all:
            by_l = {}
            for i, t, mb in self.mem_all: by_l.setdefault(i, []).append((t, mb))
            for i, s in by_l.items():
                lines.append(f"- exec. {i}: {s[0][1]} MB → {s[-1][1]} MB em {(s[-1][0] - s[0][0]) / 60:.0f} min (pico {max(m for _, m in s)} MB); "
                             + " ".join(str(m) for _, m in s[:: max(1, len(s) // 25)]))
        else: lines.append("sem amostras")
        lines += ["", "## Eventos do log", "", ", ".join(f"{k} {v}" for k, v in self.events_all.most_common()) or "—"]
        sel = Counter()
        try:
            for l in open(os.path.join(self.out, "trace.jsonl")):
                r = json.loads(l)
                if r["pad"].split() == ["SELECT"]: sel[r["p"]] += 1
        except (OSError, ValueError): pass
        lines += ["", f"SELECT apertado: P1 {sel[1]}, P2 {sel[2]}; mapas do P2 abertos (`P2's SELECT: map`): "
                      f"{self.events_all['p2_map_open']}; P2 down {self.events_all['p2_down']}; "
                      f"destrava do jogo {self.events_all['game_p2_unstick']}; guardas: relax {self.events_all['guard_relax_cut']}, "
                      f"rumble {self.events_all['guard_rumble_ended']}"]
        acts = Counter()
        for b in getattr(self, "brains", {}).values(): acts.update({f"P{b.player} {k}": v for k, v in b.counts.items()})
        lines += ["", "## O que o bot fez", "", ", ".join(f"{k} {v}" for k, v in sorted(acts.items())) or "—"]
        if self.joint_counts: lines += ["", "conjuntas: " + ", ".join(f"{k} {v}" for k, v in self.joint_counts.most_common())]
        lines += ["", "reações: " + (", ".join(f"{k} {v}" for k, v in self.reactions.most_common()) or "nenhuma")]
        with open(os.path.join(self.out, "report.md"), "w") as f: f.write("\n".join(lines) + "\n")
        with open(os.path.join(self.out, "failures.json"), "w") as f: json.dump(self.failures, f, indent=1)
        self.say(f"report: {os.path.join(self.out, 'report.md')}")


class Monitor:
    """The detectors and the reactive layer, called from the behaviour loop (~30 Hz, the work runs at 1 Hz)."""
    def __init__(self, sess, L, pads, inmenu, menu_left):
        self.s, self.L, self.pads, self.inmenu, self.menu_left = sess, L, pads, inmenu, menu_left
        self.next = 0; self.reactions = {}
        self.push_since = {p: None for p in pads}
        self.react_at = {p: 0.0 for p in pads}
        self.close_tries = {p: 0 for p in pads}
        self.shot_prev = None; self.shot_seen = set(); self.static = {"top": 0, "bot": 0}
        self.fps_seen = 0; self.low_fps = 0; self.hitch_seen = 0; self.mem_alarm = 0
        self.passive = bool(sess.args.replay)
        self.guard_seen = 0; self.ctx_due = []     # (wall due, failure dir, log line number)
        self.brains = getattr(sess, "brains", None) or {p: Brain(random.Random(0), p, len(pads) > 1) for p in pads}

    def take_reactions(self):
        r, self.reactions = self.reactions, {}
        return r

    def react(self, p, name, gen, min_gap=6):
        if self.passive: return   # a replay plays the trace only
        now = time.time()
        if now - self.react_at[p] < min_gap: return
        self.react_at[p] = now; self.reactions[p] = (name, gen)

    def menu_quiet(self, p, grace=5):
        """The bot is not in a menu step for player p, and left the last one more than grace s ago."""
        return not self.inmenu[p] and time.time() - self.menu_left[p] > grace

    def check(self):
        now = time.time()
        if now < self.next: return None
        self.next = now + 1.0
        L, st, s = self.L, self.L.state, self.s
        coop = s.args.mode == "coop"
        brains = self.brains
        crash = L.log + ".crash.txt"
        if os.path.exists(crash) and os.path.getsize(crash) > 0:
            time.sleep(3); s.crash(L, "crash report written"); return "restart"
        # hang: no log line at all, or nothing presented
        silent = now - st.last_line
        if silent > s.args.hang_s:
            s.fail(L, "hang", f"no log line for {silent:.0f} s (stall dumps in {os.path.relpath(L.dir, s.out)}/stalls)", cooldown=0)
            self.copy_stalls(); return "restart"
        with st.lock:
            fps = list(st.fps[self.fps_seen:]); self.fps_seen = len(st.fps)
            recent_fps = st.fps[-3:]
        if len(recent_fps) >= 3 and all(f[1] == 0 for f in recent_fps) and now - recent_fps[0][0] < 40:
            s.fail(L, "hang", "rsx fps 0 for 30 s (nothing presented)", cooldown=0); self.copy_stalls(); return "restart"
        any_menu = any(st.open_menus(p) for p in self.pads) or any(self.inmenu.values())
        for t, f, wd, lt in fps:
            if t < (L.t_world or now) + 20: continue
            if wd > 0 and f < s.args.low_fps and not any_menu:
                self.low_fps += 1
                if self.low_fps >= 3: s.fail(L, "fps_collapse", f"{f:.1f} fps for 3 samples of 10 s ({wd} world frames)", cooldown=300)
            else: self.low_fps = 0
        with st.lock:
            hs = st.hitches[self.hitch_seen:]; self.hitch_seen = len(st.hitches)
        for t, ms in hs:
            if t > (L.t_world or now) + 20 and ms >= s.args.freeze_ms:
                s.fail(L, "freeze", f"[vk hitch] {ms:.0f} ms in gameplay", cooldown=120)
        # memory: the game's own minute line, and the bot's look at VmRSS
        rss = L.rss_mb()
        if rss: s.rss_all.append((L.idx, round(now - s.t_start), rss))
        with st.lock: mem = list(st.mem)
        if len(mem) >= 12 and now - self.mem_alarm > 600:
            t_new, mb_new = mem[-1]
            old = [m for t, m in mem if t_new - t >= 600]
            if old and mb_new - old[-1] >= s.args.mem_growth:
                self.mem_alarm = now
                s.fail(L, "mem_growth", f"rss {old[-1]} -> {mb_new} MB in 10 min (first {mem[0][1]} MB)", cooldown=600)
        # the co-op guards (relax recursion cut, endless rumble pattern ended): every one, with the log around it
        with st.lock: gs = st.guards[self.guard_seen:]; self.guard_seen = len(st.guards)
        for t, ln, kind, line in gs:
            s.fail(L, kind, line.strip()[:400], cooldown=0)
            self.ctx_due.append((now + 20, os.path.join(s.out, s.failures[-1]["dir"]), ln))
        for item in [c for c in self.ctx_due if c[0] <= now]:
            self.ctx_due.remove(item); self.write_context(*item[1:])
        # "Erro ao salvar" loop
        with st.lock: se = [t for t in st.save_err if now - t < 10]
        if len(se) >= 20: s.fail(L, "save_error_loop", f"'Erro ao salvar' {len(se)} times in 10 s", cooldown=300)
        with st.lock: nc = [t for t in st.null_calls if now - t < 10]
        if nc: s.fail(L, "guest_null_call", f"{len(nc)} null/unresolved guest calls in 10 s", cooldown=120)
        # menus the log says are open while the bot is not in one: close them (a replay only plays the trace)
        for p in ([] if self.passive else self.pads):
            om = st.open_menus(p)
            stale = [m for m, t in om.items() if now - t > 8]
            if stale and self.menu_quiet(p, 3):
                self.close_tries[p] += 1
                use_start = self.close_tries[p] % 3 == 0
                b = brains.get(p)
                if b: self.react(p, "close_menu", b.r_close_menu(use_start), min_gap=4)
                if self.close_tries[p] >= 6:
                    s.fail(L, "menu_wont_close", f"P{p} menu {','.join(stale)} still open after {self.close_tries[p]} closes "
                                                  f"({now - min(om.values()):.0f} s)", cooldown=300)
            elif not om: self.close_tries[p] = 0
        # a pausing menu nobody owns (left to the game): both players back out of it
        if not self.passive:
            with st.lock: un = {k: t for k, t in st.unowned.items() if now - t > 8}
            if un:
                for p in self.pads:
                    if self.menu_quiet(p, 3): self.react(p, "close_unowned_menu", self.brains[p].r_close_menu(), min_gap=5)
                if now - min(un.values()) > 60:
                    s.fail(L, "unowned_menu_stuck", f"menu {','.join(un)} opened with no owner still open after "
                                                    f"{now - min(un.values()):.0f} s", cooldown=300)
        # pushing the stick, per player
        for p, pad in self.pads.items():
            if pad.pushing() and not self.inmenu[p]:
                if self.push_since[p] is None: self.push_since[p] = now
            else: self.push_since[p] = None
        if coop: self.coop_checks(now)
        else: self.solo_checks(now)
        self.shots(now)
        return None

    def write_context(self, d, ln, before=300, after=300):
        """The game log from `before` lines ahead of line ln to `after` lines past it (written 20 s later)."""
        with open(self.L.log, errors="replace") as f:
            lines = f.read().splitlines()
        with open(os.path.join(d, "log_context.txt"), "w") as f:
            for i in range(max(0, ln - before), min(len(lines), ln + after)):
                f.write(("=> " if i == ln - 1 else "   ") + lines[i] + "\n")

    def flush_context(self):
        for item in self.ctx_due: self.write_context(*item[1:])
        self.ctx_due = []

    def copy_stalls(self):
        """A hang: the host stacks of the game (our own child) and the runtime's stall dumps, before the kill."""
        d = os.path.join(self.s.out, self.s.failures[-1]["dir"])
        pid = self.L.game_pid()
        if pid:
            with open(os.path.join(d, "stacks.txt"), "w") as f:
                subprocess.run(["timeout", "60", "eu-stack", "-p", str(pid)], stdout=f, stderr=subprocess.STDOUT, check=False)
        for sub in ("stalls", "freezes"):
            for src in glob.glob(os.path.join(self.L.dir, sub, "*"))[:12]:
                shutil.copy(src, d)

    def coop_checks(self, now):
        L, st, s = self.L, self.L.state, self.s
        brains = self.brains
        settled = L.t_world and now - L.t_world > 30
        with st.lock: ticks = list(st.ticks)[-3:]; p2 = list(st.p2pos); p1 = list(st.p1eye)
        # world paused while nobody asked for it
        if settled and len(ticks) >= 2 and all(t[1] == 0 for t in ticks[-2:]) and now - ticks[-1][0] < 5:
            if not st.menu2_pause and not (self.inmenu[1] and self.inmenu[2]):
                s.fail(L, "world_paused", f"hero1 vf83 0 for {len(ticks)} samples of 2 s, menu2 pause off, "
                                          f"open menus P1 {list(st.open_menus(1))} P2 {list(st.open_menus(2))}", cooldown=120)
        # P2's hero reads the null pad while it has no menu
        if settled and len(ticks) >= 3 and all(t[5] == NULL_PAD for t in ticks) and not st.open_menus(2) \
                and self.menu_quiet(2, 6) and now - ticks[-1][0] < 5:
            s.fail(L, "p2_null_pad", f"clone +2B4 = {NULL_PAD} (null pad) for 6 s with no P2 menu open", cooldown=120)
        # P2 not moving while its stick is pushed
        ps = self.push_since[2]
        if settled and ps and now - ps > 3:
            win = [q for q in p2 if q[0] >= ps + 1]
            if len(win) >= 3:
                d = max(math.hypot(q[1] - win[0][1], q[2] - win[0][2]) for q in win)
                dz = max(abs((q[3] or 0) - (win[0][3] or 0)) for q in win)
                if d < 60 and dz < 60:
                    self.react(2, "p2_turn_around", brains[2].r_turn_around())
                    if now - ps > s.args.p2_stuck_s and not st.open_menus(2):
                        b2b4 = ticks[-1][5] if ticks else "?"
                        s.fail(L, "p2_stuck", f"clone at ({win[-1][1]},{win[-1][2]},{win[-1][3]}) moved {d:.0f} cm in "
                                              f"{now - ps:.0f} s of stick push; +2B4 {b2b4}", cooldown=120)
        # P1 into a wall: turn around (no failure: walls are walls)
        ps1 = self.push_since[1]
        if settled and ps1 and now - ps1 > 6:
            win = [q for q in p1 if q[0] >= ps1]
            if len(win) >= 2 and max(math.dist(q[1:], win[0][1:]) for q in win) < 40:
                self.react(1, "p1_turn_around", brains[1].r_turn_around())

    def solo_checks(self, now):
        pass   # solo has no position in the log; the screenshot detector covers "nothing changes"

    def shots(self, now):
        L, s = self.L, self.s
        files = sorted(glob.glob(os.path.join(L.dir, "shots", "*.ppm")), key=os.path.getmtime)
        for old in files[:-s.args.keep_shots]:
            try: os.remove(old)
            except OSError: pass
        files = files[-s.args.keep_shots:]
        new = [f for f in files[-2:] if f not in self.shot_seen and now - os.path.getmtime(f) > 0.5]
        for f in new:
            self.shot_seen.add(f)
            img = ppm_small(f)
            if img is None: continue
            prev, self.shot_prev = self.shot_prev, img
            if prev is None or prev.shape != img.shape: continue
            h = img.shape[0]
            halves = {"top": slice(0, h // 2), "bot": slice(h // 2, h)} if s.args.mode == "coop" else {"top": slice(0, h)}
            for k, sl in halves.items():
                diff = float(abs(img[sl] - prev[sl]).mean())
                p = 1 if k == "top" else 2
                quiet = self.menu_quiet(p, 3) and not self.L.state.open_menus(p)
                if diff < 0.4 and quiet and self.pads[p].pushing():
                    self.static[k] += 1
                    if s.args.mode == "solo" and self.static[k] >= 2:
                        self.react(1, "p1_turn_around", self.brains[1].r_turn_around())
                    if self.static[k] >= s.args.static_shots:
                        s.fail(L, "picture_frozen", f"{'P' + str(p) + ' half' if s.args.mode == 'coop' else 'screen'} "
                                                    f"unchanged over {self.static[k]} shots (diff {diff:.2f}) while the stick is pushed", cooldown=300)
                else: self.static[k] = 0

# ---------------------------------------------------------------------------------------------- main

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--mode", choices=("solo", "coop"), default="solo")
    ap.add_argument("--minutes", type=float, default=25)
    ap.add_argument("--seed", type=int, default=None)
    ap.add_argument("--out", default=None)
    ap.add_argument("--bin", default=BIN_DEFAULT)
    ap.add_argument("--replay", default=None, help="an inputs.jsonl (failure slice) or trace.jsonl to play back")
    ap.add_argument("--env", action="append", default=[], help="extra KEY=VALUE for the game")
    ap.add_argument("--max-launches", type=int, default=8)
    ap.add_argument("--profile", choices=("default", "stress"), default="default",
                    help="stress: P2 into the water, both shooting, P1's map open/close often")
    ap.add_argument("--hang-s", type=float, default=30)
    ap.add_argument("--low-fps", type=float, default=20)
    ap.add_argument("--freeze-ms", type=float, default=1000)
    ap.add_argument("--mem-growth", type=int, default=300, help="MB in 10 min")
    ap.add_argument("--p2-stuck-s", type=float, default=10)
    ap.add_argument("--static-shots", type=int, default=6)
    ap.add_argument("--shot-every", type=int, default=301, help="3D frames between shots (odd: split halves alternate)")
    ap.add_argument("--keep-shots", type=int, default=16)
    args = ap.parse_args()
    if args.seed is None: args.seed = random.randrange(1 << 30)
    if player_is_playing():
        print("autoplay: the player's game is running, not starting", file=sys.stderr); return 2
    if not os.path.exists(FAST_LIB):
        print(f"autoplay: {FAST_LIB} missing", file=sys.stderr); return 1
    s = Session(args)
    def on_sig(sig, _):
        s.ended_by = f"signal {sig}"
        raise KeyboardInterrupt
    signal.signal(signal.SIGTERM, on_sig)
    s.say(f"autoplay {args.mode} {args.minutes} min seed {args.seed} -> {s.out}")
    try:
        s.run()
    except KeyboardInterrupt:
        for L in s.launches:
            if L.alive(): L.stop()
        s.report()
    return 0 if s.ended_by in ("time", "replay done") else 3

if __name__ == "__main__":
    sys.exit(main())
