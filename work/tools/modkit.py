#!/usr/bin/env python3
"""modkit: the mod creator's tool for the inFAMOUS 2 PC port (Python 3, standard library only).

  modkit.py new <name> [--files] [--author A] [--mods-dir DIR]   a mod folder to fill in
  modkit.py validate <mod> [--strict] [--elf EBOOT.elf]           check it the way the port reads it
  modkit.py pack <mod> [-o OUT.zip]                               a zip the Mods tab installs
  modkit.py dump-help                                             how to dump textures and shaders

<mod> is a folder, or a folder name inside the mods directory (--mods-dir, $PS3_MODS_DIR, ./mods).
Guide: docs/MODDING.md. The rules below are the port's own, ported from
work/port/modfmt.cpp, work/port/modpatch.cpp and the toolkit's loaders
(rsx_remaster_texpack.c, rsx_remaster_shader.c, ppu_fs_modfmt.h); work/tests/modkit_test.py
checks them against the C++ parser.
"""
import argparse
import json
import os
import re
import struct
import sys
import zipfile

# ---------------------------------------------------------------- rules shared with modfmt.cpp
MOD_EXT = {"json", "xpps", "xpp", "dds", "bin", "png", "jpg", "jpeg", "txt", "md", "ini", "hlsl", "patch", "bik"}
PROGRAM_EXT = {
    "exe", "dll", "bat", "cmd", "ps1", "psm1", "psd1", "ps1xml", "vbs", "vbe", "vb", "js", "jse", "wsf", "wsh", "ws",
    "msi", "msp", "mst", "scr", "com", "pif", "cpl", "hta", "lnk", "url", "scf", "inf", "reg", "chm", "msc",
    "py", "pyw", "pyc", "pyo", "pyd", "pyz", "jar", "class", "sys", "drv", "ocx", "efi", "xll", "gadget",
    "application", "appx", "appxbundle", "msix", "msixbundle", "sh", "so", "dylib", "elf", "apk", "app",
    "bash", "zsh", "fish", "pl", "rb", "php", "desktop", "run", "appimage",
}
MAX_FILE = 512 << 20
MAX_TOTAL = 2 << 30
MAX_ENTRIES = 20000
MAX_JSON = 1 << 20
DEVICE = {"con", "prn", "aux", "nul", "clock$"}


def part_problem(p):
    """Why one path part cannot be used, or None (modfmt.cpp part_ok)."""
    if not p:
        return "an empty part in a path"
    if p in (".", ".."):
        return "a . or .. in a path"
    for c in p:
        if ord(c) < 0x20 or ord(c) > 0x7E:
            return "a character outside plain ASCII"
        if c in '<>:"|?*\\':
            return "a character a file name cannot have"
    if p[-1] in ". ":
        return "a name that ends in a dot or a space"
    b = p.split(".", 1)[0].lower()
    if b in DEVICE or (len(b) == 4 and b[:3] in ("com", "lpt") and b[3].isdigit()):
        return "a device name"
    return None


def rel_problem(rel):
    for part in rel.replace("\\", "/").split("/"):
        w = part_problem(part)
        if w:
            return w
    return None


def ext_of(name):
    return name.rsplit(".", 1)[1].lower() if "." in name else ""


# ---------------------------------------------------------------- names the game's loaders take
def tex_pack_key(name):
    """rsx_remaster_texpack.c tp_parse_key: 16 hex, then _ . or -, ending .png/.PNG/.dds/.DDS. Returns the key or None."""
    if len(name) < 20 or not re.fullmatch(r"[0-9a-fA-F]{16}", name[:16]) or name[16] not in "_.-":
        return None
    if name[-4:] not in (".png", ".PNG", ".dds", ".DDS"):
        return None
    return int(name[:16], 16)


def shader_file_name(name):
    """rsx_remaster_shader.c parse_name: (hash, is_ps, is_patch) or None."""
    m = re.fullmatch(r"([vp])s_([0-9a-fA-F]{16})\.(hlsl|patch)", name)
    if not m:
        return None
    return int(m.group(2), 16), m.group(1) == "p", m.group(3) == "patch"


_TEX_PATCH = re.compile(r"(?:^|_)(?:data)?([0-9a-f]{8})_.*?(\d+)x(\d+)_(DXT[135])_m(\d+)\.dds$", re.I)
_XPPS_PATCH = re.compile(r"^file_(\d+)_([0-9a-f]{8})(?:_offset_([0-9a-f]{8}))?\.bin$", re.I)


def parse_tex_patch_name(name):
    m = _TEX_PATCH.search(name)
    if not m:
        return None
    return int(m.group(1), 16), int(m.group(2)), int(m.group(3)), m.group(4).upper(), int(m.group(5))


def parse_xpps_patch_name(name):
    m = _XPPS_PATCH.match(name)
    if not m:
        return None
    return int(m.group(1)), int(m.group(2), 16), m.group(3) is not None, int(m.group(3), 16) if m.group(3) else 0


# ---------------------------------------------------------------- JSON with comments and trailing commas (the Manager's reader)
def loads_lenient(text):
    if text.startswith("﻿"):
        text = text[1:]
    out, i, n, in_str = [], 0, len(text), False
    while i < n:
        c = text[i]
        if in_str:
            out.append(c)
            if c == "\\" and i + 1 < n:
                out.append(text[i + 1])
                i += 1
            elif c == '"':
                in_str = False
        elif c == '"':
            in_str = True
            out.append(c)
        elif text.startswith("//", i):
            while i < n and text[i] != "\n":
                i += 1
            continue
        elif text.startswith("/*", i):
            e = text.find("*/", i + 2)
            i = n if e < 0 else e + 2
            continue
        else:
            out.append(c)
        i += 1
    s = re.sub(r",(\s*[}\]])", r"\1", "".join(out))
    return json.loads(s)


def read_json(path):
    if os.path.getsize(path) > MAX_JSON:
        raise ValueError("over 1 MB")
    with open(path, "r", encoding="utf-8") as f:
        return loads_lenient(f.read())


# ---------------------------------------------------------------- data patches (work/port/modpatch.cpp)
KMEM_LO, KMEM_HI = 0x10000, 0x10000000
MAX_PATCHES, MAX_WRITES, MAX_BYTES_OP = 512, 1024, 4096
# BCUS98125 01.00: (addr, size, exec)
DEFAULT_LAYOUT = [(0x10000, 0x8B96E8, True), (0x8D0000, 0x25DF88, False)]


class Patch:
    def __init__(self, pid, line, fname):
        self.id, self.name, self.line, self.file = pid, pid, line, fname
        self.description = self.author = ""
        self.def_on, self.when, self.delay, self.rodata = True, "load", 0, False
        self.writes, self.guards, self.err = [], [], ""  # writes: (op, addr, bytes, line)


def _int_image(t, n):
    m = re.fullmatch(r"([+-]?)(0[xX][0-9a-fA-F]+|[0-9]+)", t)
    if not m or (m.group(2)[:2].lower() == "0x" and len(m.group(2)) == 2):
        raise ValueError('"%s" is not a number (decimal, or 0x.. hex)' % t)
    mag = int(m.group(2), 0) if m.group(2)[:2].lower() == "0x" else int(m.group(2), 10)
    if mag >= 1 << 64:
        raise ValueError('"%s" is not a number (decimal, or 0x.. hex)' % t)
    bits = n * 8
    if m.group(1) == "-":
        if mag > 1 << (bits - 1):
            raise ValueError("%s does not fit in %d byte(s)" % (t, n))
        v = (1 << 64) - mag if mag else 0
        v &= (1 << bits) - 1
    else:
        if bits < 64 and mag >= 1 << bits:
            raise ValueError("%s does not fit in %d byte(s)" % (t, n))
        v = mag
    return v.to_bytes(n, "big")


def _float_image(t, dbl):
    try:
        if not re.fullmatch(r"[+-]?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?", t) and t.lower() not in ("inf", "-inf", "+inf", "nan", "infinity", "-infinity"):
            raise ValueError
        d = float(t)
    except ValueError:
        raise ValueError('"%s" is not a finite number' % t)
    if d != d or d in (float("inf"), float("-inf")):
        raise ValueError('"%s" is not a finite number' % t)
    if dbl:
        return struct.pack(">d", d)
    if abs(d) > 3.4028234663852886e38:
        raise ValueError("%s is too big for a 32-bit float" % t)
    return struct.pack(">f", d)


def _bytes_image(t):
    out = bytearray()
    for tok in t.split():
        if tok[:2].lower() == "0x":
            tok = tok[2:]
        if not tok or len(tok) % 2:
            raise ValueError('bytes come in pairs of hex digits ("%s")' % tok)
        if not re.fullmatch(r"[0-9a-fA-F]+", tok):
            raise ValueError('"%s" is not hex' % tok)
        out += bytes.fromhex(tok)
        if len(out) > MAX_BYTES_OP:
            raise ValueError("more than %d bytes in one line" % MAX_BYTES_OP)
    if not out:
        raise ValueError("no bytes")
    return bytes(out)


def value_image(op, t):
    if op == "be8":
        return _int_image(t, 1)
    if op == "be16":
        return _int_image(t, 2)
    if op == "be32":
        return _int_image(t, 4)
    if op == "be64":
        return _int_image(t, 8)
    if op == "bef32":
        return _float_image(t, False)
    if op == "bef64":
        return _float_image(t, True)
    return _bytes_image(t)


OPS = ("be8", "be16", "be32", "be64", "bef32", "bef64", "bytes")


def _yes(v):
    v = v.lower()
    if v in ("yes", "on", "true", "1"):
        return True
    if v in ("no", "off", "false", "0"):
        return False
    return None


def parse_patch_text(text, fname="t.ini"):
    """-> (patches, notes), the same rules as modpatch::parse_text."""
    out, notes, ids, cur = [], [], set(), None
    if text.startswith("﻿"):
        text = text[1:]

    def note(ln, m):
        notes.append("%s:%d: %s" % (fname, ln, m))

    def fail(ln, m):
        if cur is not None and not cur.err:
            cur.err = "line %d: %s" % (ln, m)
        note(ln, m)

    for ln, raw in enumerate(text.split("\n"), 1):
        line = raw.strip()
        if not line or line[0] in ";#":
            continue
        if line[0] == "[":
            c = line.find("]")
            pid = line[1:c].strip() if c >= 0 else ""
            if len(out) >= MAX_PATCHES:
                note(ln, "too many patches in one file")
                break
            cur = Patch(pid, ln, fname)
            out.append(cur)
            if not re.fullmatch(r"[A-Za-z0-9_.\-]{1,64}", pid):
                fail(ln, 'a [section] names a patch: letters, digits, _ - . only, up to 64 ("%s")' % pid)
            elif pid.lower() in ids:
                fail(ln, "two patches named %s in this file" % pid)
            else:
                ids.add(pid.lower())
            continue
        eq = line.find("=")
        if eq < 0:
            fail(ln, "not a `key = value` line: " + line[:40])
            continue
        if cur is None:
            note(ln, "a line outside any [patch]: ignored")
            continue
        key, val = line[:eq].strip().lower(), line[eq + 1:].strip()
        kt = key.split()
        if not kt:
            fail(ln, "no key before =")
            continue
        text_key = len(kt) == 1 and kt[0] in ("name", "description", "note", "author")
        if not text_key:
            m = re.search(r"\s[;#]", val)
            if m:
                val = val[:m.start()].strip()
        if len(kt) == 1:
            k = kt[0]
            if k == "name":
                cur.name = val[:96] if val else cur.id
            elif k in ("description", "note"):
                cur.description = val[:400]
            elif k == "author":
                cur.author = val[:64]
            elif k == "default":
                b = _yes(val)
                if b is None:
                    fail(ln, "default is on or off")
                else:
                    cur.def_on = b
            elif k == "rodata":
                b = _yes(val)
                if b is None:
                    fail(ln, "rodata is yes or no")
                else:
                    cur.rodata = b
            elif k == "game":
                pass
            elif k == "apply":
                v = val.lower()
                if v == "load":
                    cur.when = "load"
                elif v == "frame":
                    cur.when = "frame"
                elif re.match(r"after[ \t]", v):
                    m = re.fullmatch(r"\+?(0[xX][0-9a-fA-F]+|[0-9]+)", v[6:].strip())
                    ms = int(m.group(1), 0) if m and m.group(1)[:2].lower() == "0x" else (int(m.group(1)) if m else -1)
                    if ms < 0 or ms > 600000:
                        fail(ln, "apply = after <milliseconds, 0-600000>")
                    else:
                        cur.when, cur.delay = "after", ms
                else:
                    fail(ln, "apply is load, frame or after <ms>")
            else:
                fail(ln, 'unknown key "%s"' % k)
            continue
        guard = kt[0] == "expect"
        o = 1 if guard else 0
        ok = len(kt) == o + 2 and kt[o] in OPS and re.fullmatch(r"(0[xX])?[0-9a-fA-F]{1,8}", kt[o + 1]) is not None
        if ok and kt[o + 1][:2].lower() == "0x" and len(kt[o + 1]) == 2:
            ok = False
        if not ok:
            fail(ln, 'unknown line "%s" (a write is `be32 0xADDRESS = value`; a guard is `expect be32 0xADDRESS = value`)' % key)
            continue
        addr = int(kt[o + 1], 16)
        try:
            img = value_image(kt[o], val)
        except ValueError as e:
            fail(ln, str(e))
            continue
        if guard:
            if len(cur.guards) >= MAX_WRITES:
                fail(ln, "too many guards")
                continue
            cur.guards.append((addr, img, ln))
        else:
            if len(cur.writes) >= MAX_WRITES:
                fail(ln, "too many writes in one patch")
                continue
            cur.writes.append((kt[o], addr, img, ln))
    for p in out:
        if not p.err and not p.writes:
            p.err = "no writes"
            note(p.line, "[%s] has no writes" % p.id)
    return out, notes


def read_elf_layout(path):
    with open(path, "rb") as f:
        h = f.read(64)
        if len(h) < 64 or h[:4] != b"\x7fELF" or h[4] != 2 or h[5] != 2:
            raise ValueError("not a big-endian ELF64")
        phoff = struct.unpack(">Q", h[0x20:0x28])[0]
        phentsize, phnum = struct.unpack(">HH", h[0x36:0x3A])
        if phentsize < 56 or not 0 < phnum <= 64:
            raise ValueError("odd program header table")
        segs = []
        for i in range(phnum):
            f.seek(phoff + i * phentsize)
            ph = f.read(56)
            if len(ph) < 56:
                raise ValueError("short program header table")
            typ, flags = struct.unpack(">II", ph[:8])
            vaddr, memsz = struct.unpack(">QQ", ph[16:24] + ph[40:48])
            if typ == 1 and memsz and vaddr + memsz <= 1 << 32:
                segs.append((vaddr, memsz, bool(flags & 1)))
    if not segs:
        raise ValueError("no loadable segment")
    return segs


def first_in_exec(p, layout):
    for w in p.writes:
        a, n = w[1], len(w[2])
        for sa, ss, ex in layout:
            if ex and a < sa + ss and sa < a + n:
                return w
    return None


def check_patch(p, layout):
    """'' when the patch may touch memory, else why not (modpatch::check)."""
    def in_mem(a, n):
        return a >= KMEM_LO and a + n <= KMEM_HI
    for op, a, img, ln in p.writes:
        if not in_mem(a, len(img)):
            return "line %d: 0x%08X is outside main memory (0x00010000-0x0FFFFFFF)" % (ln, a)
    for a, img, ln in p.guards:
        if not in_mem(a, len(img)):
            return "line %d: the guard at 0x%08X is outside main memory" % (ln, a)
    w = first_in_exec(p, layout)
    if w and not p.rodata:
        return ("line %d: 0x%08X is inside the executable segment; the game's code is recompiled, so a write there changes "
                "nothing (read-only data past the code needs `rodata = yes`)" % (w[3], w[1]))
    return ""


def load_mod_patches(mod):
    pd = os.path.join(mod, "patches")
    res, notes, ids = [], [], set()
    if os.path.islink(pd) or not os.path.isdir(pd):
        return res, notes
    names = sorted(n for n in os.listdir(pd)
                   if n.lower().endswith(".ini") and not n.startswith(".") and os.path.isfile(os.path.join(pd, n)) and not os.path.islink(os.path.join(pd, n)))[:32]
    for n in names:
        p = os.path.join(pd, n)
        if os.path.getsize(p) > 1 << 20:
            notes.append("%s: over 1 MB, not read" % n)
            continue
        with open(p, "rb") as f:
            text = f.read().decode("utf-8", "replace")
        ps, nt = parse_patch_text(text, n)
        notes += nt
        for q in ps:
            if not q.err:
                if q.id.lower() in ids:
                    q.err = "another patch of this mod already has the id " + q.id
                else:
                    ids.add(q.id.lower())
            res.append(q)
    return res, notes


# ---------------------------------------------------------------- file reading helpers
def png_info(path):
    with open(path, "rb") as f:
        h = f.read(33)
    if len(h) < 33 or h[:8] != b"\x89PNG\r\n\x1a\n" or h[12:16] != b"IHDR":
        return None
    return struct.unpack(">II", h[16:24])


def dds_problem(path):
    """The toolkit's tp_load_dds rules (a DX10 DDS holding BC7). Returns (problem|None, w, h, mips)."""
    with open(path, "rb") as f:
        b = f.read()
    if len(b) < 148 or b[:4] != b"DDS " or struct.unpack("<I", b[4:8])[0] != 124:
        return "not a DDS file (or too short)", 0, 0, 0
    h, w = struct.unpack("<II", b[12:20])
    flags = struct.unpack("<I", b[8:12])[0]
    mips = struct.unpack("<I", b[28:32])[0] if flags & 0x20000 else 1
    if b[84:88] != b"DX10":
        return "no DX10 header: save it as BC7 (BC7_UNORM or BC7_UNORM_SRGB)", w, h, mips
    dxgi, dim, _, arr = struct.unpack("<IIII", b[128:144])
    if dxgi not in (98, 99):
        return "DXGI format %d: the port reads BC7 only (98 or 99)" % dxgi, w, h, mips
    if dim != 3 or arr > 1:
        return "must be one 2D image (no cube map or array)", w, h, mips
    if not w or not h or w > 16384 or h > 16384:
        return "size %dx%d is outside 1..16384" % (w, h), w, h, mips
    mips = mips or 1
    need0 = ((w + 3) // 4) * 16 * ((h + 3) // 4)
    if 148 + need0 > len(b):
        return "the file is too short for even its first level", w, h, mips
    return None, w, h, mips


# ---------------------------------------------------------------- validate
class Report:
    def __init__(self):
        self.items = []

    def error(self, m):
        self.items.append(("ERROR", m))

    def warn(self, m):
        self.items.append(("warn", m))

    def info(self, m):
        self.items.append(("info", m))

    @property
    def errors(self):
        return sum(1 for k, _ in self.items if k == "ERROR")

    @property
    def warnings(self):
        return sum(1 for k, _ in self.items if k == "warn")


def resolve_mod(arg, mods_dir):
    if os.path.isdir(arg):
        return os.path.abspath(arg)
    p = os.path.join(mods_dir, arg)
    if os.path.isdir(p):
        return os.path.abspath(p)
    raise SystemExit("modkit: no mod folder %r (looked in %s)" % (arg, mods_dir))


def default_mods_dir(opt):
    if opt:
        return opt
    env = os.environ.get("PS3_MODS_DIR")
    if env:
        return env
    if os.path.isdir("mods"):
        return "mods"
    root = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
    return os.path.join(root, "mods")


def walk_files(mod):
    """(rel, abs) of every regular file, links skipped (the port ignores links), depth-limited like the port."""
    out, links = [], []
    for dp, dn, fn in os.walk(mod):
        rel_dir = os.path.relpath(dp, mod)
        depth = 0 if rel_dir == "." else rel_dir.count(os.sep) + 1
        keep = []
        for d in dn:
            if os.path.islink(os.path.join(dp, d)):
                links.append(os.path.relpath(os.path.join(dp, d), mod))
            else:
                keep.append(d)
        dn[:] = keep
        for f in fn:
            a = os.path.join(dp, f)
            r = os.path.relpath(a, mod).replace(os.sep, "/")
            if os.path.islink(a):
                links.append(r)
            else:
                out.append((r, a))
        if depth > 12:
            dn[:] = []
    return sorted(out), links


def mod_roots_all(mod, modular):
    """Folders holding kit content: the mod's own, and (modular mods) each option's."""
    roots = [mod]
    if modular:
        for g in modular:
            for o in g["opts"]:
                for p in o["paths"]:
                    d = os.path.join(mod, p)
                    if os.path.isdir(d) and d not in roots:
                        roots.append(d)
    return roots


def read_modular(mod, rep):
    path = os.path.join(mod, "modular.json")
    if not os.path.isfile(path):
        return None
    try:
        j = read_json(path)
    except Exception as e:
        rep.error("modular.json: %s" % e)
        return None
    if not isinstance(j, dict):
        rep.error("modular.json: the top level must be an object")
        return None
    groups, used = [], set()

    def opt(node, fallback):
        i = str(node.get("id", node.get("name", fallback)))
        clean = re.sub(r"[\x00-\x1f,\[\]=#;]", "_", i) or fallback
        if clean != i:
            rep.warn("modular.json: the id %r has characters the settings file cannot keep; it is read as %r" % (i, clean))
        u, k = clean, 2
        while u.lower() in used:
            u, k = "%s_%d" % (clean, k), k + 1
        used.add(u.lower())
        paths = []
        for p in node.get("paths", []) if isinstance(node.get("paths", []), list) else []:
            if not isinstance(p, str):
                continue
            n = "/".join(x for x in p.replace("\\", "/").split("/") if x and x != ".")
            if n and n.lower() not in [q.lower() for q in paths]:
                paths.append(n)
        for p in paths:
            if ".." in p or p.startswith("."):
                rep.error("modular.json: option %r names %r: paths stay inside the mod, no .. or dot folders" % (u, p))
            elif not os.path.isdir(os.path.join(mod, p)):
                rep.warn("modular.json: option %r names the folder %r, which does not exist" % (u, p))
        return {"id": u, "name": str(node.get("name", u)) or u, "paths": [p for p in paths if ".." not in p and not p.startswith(".")]}

    if isinstance(j.get("modules"), list):
        g = {"id": "", "name": "", "dropdown": False, "opts": []}
        for k, x in enumerate(j["modules"], 1):
            if isinstance(x, dict):
                g["opts"].append(opt(x, "module_%d" % k))
        if g["opts"]:
            groups.append(g)
    if isinstance(j.get("groups"), list):
        for k, gr in enumerate(j["groups"], 1):
            if not isinstance(gr, dict):
                continue
            gid = str(gr.get("id", "group_%d" % k))
            g = {"id": gid, "name": str(gr.get("name", gid)), "dropdown": str(gr.get("type", "toggle")).lower() == "dropdown", "opts": []}
            if not isinstance(gr.get("options"), list):
                rep.warn("modular.json: group %r has no options" % gid)
                continue
            for n, o in enumerate(gr["options"], 1):
                if isinstance(o, dict):
                    g["opts"].append(opt(o, "%s_option_%d" % (gid, n)))
            if g["opts"]:
                groups.append(g)
    if not groups:
        rep.warn("modular.json has no modules or groups: it is ignored and files/ applies")
    return groups


def check_shader_patch(path, rep, rel):
    with open(path, "rb") as f:
        t = f.read().decode("utf-8", "replace").replace("\r\n", "\n")
    p, blocks = 0, 0
    while True:
        f0 = t.find("@@ find\n", p)
        if f0 < 0:
            break
        f0 += 8
        r0 = t.find("@@ replace\n", f0)
        if r0 < 0:
            rep.error("%s: an `@@ find` has no `@@ replace` after it" % rel)
            return
        e0 = t.find("@@ end", r0 + 11)
        if e0 < 0:
            rep.error("%s: an `@@ replace` has no `@@ end` after it" % rel)
            return
        if r0 == f0:
            rep.error("%s: an empty `@@ find` never matches" % rel)
        blocks += 1
        p = e0 + 6
    if not blocks:
        rep.error("%s: no `@@ find` / `@@ replace` / `@@ end` block (the port reads nothing from it)" % rel)
    elif "@@ find" in t[p:]:
        rep.warn("%s: text after the last block holds an unfinished `@@ find`" % rel)


def kit_claims(mod, modular):
    """What a mod changes, for clash checks: {key: detail} per category. Same keys as modfmt.cpp conflicts()."""
    claims = {"texture": {}, "shader": {}, "file": {}, "texture patch": {}, "xpps": [], "patch": []}
    for base in mod_roots_all(mod, modular):
        td = os.path.join(base, "textures")
        if os.path.isdir(td) and not os.path.islink(td):
            for n in os.listdir(td):
                k = tex_pack_key(n)
                if k is not None and os.path.isfile(os.path.join(td, n)):
                    claims["texture"]["%016x" % k] = n
        sd = os.path.join(base, "shaders")
        if os.path.isdir(sd) and not os.path.islink(sd):
            for n in os.listdir(sd):
                s = shader_file_name(n)
                if s and os.path.isfile(os.path.join(sd, n)):
                    claims["shader"]["%s_%016x" % ("ps" if s[1] else "vs", s[0])] = n
    roots = [os.path.join(mod, "files")] if os.path.isdir(os.path.join(mod, "files")) else [mod]
    if modular:
        roots = [os.path.join(mod, p) for g in modular for o in g["opts"] for p in o["paths"] if os.path.isdir(os.path.join(mod, p))]
    for root in roots:
        for rel, a in walk_files(root)[0]:
            parts = rel.split("/")
            low = [x.lower() for x in parts]
            pf = next((i for i in range(len(parts) - 2) if low[i] in ("texture_patches", "xpps_patches")), None)
            if pf is not None:
                if pf + 3 != len(parts):
                    continue
                target = low[pf + 1]
                if low[pf] == "texture_patches":
                    t = parse_tex_patch_name(parts[-1])
                    if t:
                        claims["texture patch"]["%s@0x%08X" % (target, t[0])] = parts[-1]
                else:
                    x = parse_xpps_patch_name(parts[-1])
                    if x:
                        sz = os.path.getsize(a)
                        claims["xpps"].append(("%s packed file %d" % (target, x[0]), x[3] if x[2] else 0, (x[3] + sz) if x[2] else 1 << 40, parts[-1]))
            elif low[-1].endswith((".xpps", ".xpp")):
                claims["file"][low[-1]] = rel
    if os.path.isdir(os.path.join(mod, "files")) and not modular:
        for rel, a in walk_files(os.path.join(mod, "files"))[0]:
            if not rel.lower().endswith((".xpps", ".xpp")) and "texture_patches/" not in rel.lower() and "xpps_patches/" not in rel.lower():
                claims["file"][rel.lower()] = rel
    ps, _ = load_mod_patches(mod)
    for p in ps:
        if not p.err:
            for op, a, img, ln in p.writes:
                claims["patch"].append((p.id, a, a + len(img)))
    return claims


def validate(mod, mods_dir, elf=None):
    rep = Report()
    name = os.path.basename(mod.rstrip("/"))
    rep.info("checking %s" % mod)
    if part_problem(name) or any(c in name for c in ";#=[],"):
        rep.error("the folder name %r cannot be used by the port (ASCII only, no ; # = [ ] ,)" % name)
    # -- mod.json
    mj = os.path.join(mod, "mod.json")
    info = {}
    if not os.path.isfile(mj):
        rep.error("no mod.json: the Mods tab's zip install needs one with \"game\": \"inf2\" (modkit.py new makes it)")
    else:
        try:
            info = read_json(mj)
            if not isinstance(info, dict):
                raise ValueError("the top level must be an object")
        except Exception as e:
            rep.error("mod.json is not valid JSON: %s" % e)
            info = {}
        g = str(info.get("game", "")).lower() if info else ""
        gk = {"inf2": "inf2", "infamous2": "inf2", "i2": "inf2", "inf1": "inf1", "infamous1": "inf1", "infamous": "inf1",
              "fob": "fob", "festivalofblood": "fob", "festival_of_blood": "fob"}.get(g, g)
        if info and gk != "inf2":
            rep.error('mod.json "game" must be "inf2" (it is %r)' % (info.get("game"),))
        if info and not info.get("name"):
            rep.warn('mod.json has no "name": the folder name is shown')
        if info and not info.get("version"):
            rep.warn('mod.json has no "version"')
    # -- every file
    files, links = walk_files(mod)
    for l in links:
        rep.warn("%s is a link: the port ignores links in a mod and zips leave them out" % l)
    if len(files) > MAX_ENTRIES:
        rep.error("%d files: the zip install takes at most %d" % (len(files), MAX_ENTRIES))
    total, seen_lower = 0, {}
    for rel, a in files:
        w = rel_problem(rel)
        if w:
            rep.error("%s: %s (the zip install refuses it)" % (rel, w))
        size = os.path.getsize(a)
        total += size
        if size > MAX_FILE:
            rep.error("%s is over 512 MB" % rel)
        e = ext_of(rel)
        if e in PROGRAM_EXT:
            rep.error("%s: a program file (.%s): the zip install refuses a zip that holds one" % (rel, e))
        elif e not in MOD_EXT:
            rep.warn("%s: .%s is not a mod file type; the zip install leaves it out" % (rel, e or "(none)"))
        if rel.startswith(".") or "/." in rel:
            rep.warn("%s is hidden: not packed" % rel)
        if rel.lower() in seen_lower:
            rep.error("%s and %s differ only in case (two files of the same name in a zip)" % (rel, seen_lower[rel.lower()]))
        seen_lower[rel.lower()] = rel
    if total > MAX_TOTAL:
        rep.error("the mod unpacks to more than 2 GB")
    # -- modular.json
    modular = read_modular(mod, rep)
    # -- the kit folders (the mod's, and each option's)
    n_tex = n_sh = n_pa = n_loose = n_mgr = 0
    for base in mod_roots_all(mod, modular):
        td = os.path.join(base, "textures")
        label = os.path.relpath(td, mod)
        if os.path.isdir(td) and not os.path.islink(td):
            keys = {}
            for n in sorted(os.listdir(td)):
                p = os.path.join(td, n)
                rel = os.path.join(label, n)
                if not os.path.isfile(p) or os.path.islink(p):
                    continue
                k = tex_pack_key(n)
                if k is None:
                    rep.warn("%s: ignored by the game: a texture's name starts with the 16 hex digits of its hash, then _ . or -, and ends in .png or .dds (exact case)" % rel)
                    continue
                n_tex += 1
                keys.setdefault(k, []).append(n)
                if n.endswith((".png", ".PNG")):
                    wh = png_info(p)
                    if not wh:
                        rep.error("%s: not a valid PNG" % rel)
                        continue
                    w, h = wh
                    if not (0 < w <= 16384 and 0 < h <= 16384):
                        rep.error("%s: size %dx%d is outside 1..16384" % (rel, w, h))
                    m = re.search(r"_(\d+)x(\d+)", n[16:])
                    if m and (int(m.group(1)), int(m.group(2))) != (w, h):
                        rep.info("%s: the name says %sx%s, the image is %dx%d (any size works: the name's size is only a label)" % (rel, m.group(1), m.group(2), w, h))
                else:
                    prob, w, h, mips = dds_problem(p)
                    if prob:
                        rep.error("%s: %s" % (rel, prob))
                    elif mips < 2 and max(w, h) > 4:
                        rep.warn("%s: one mip level only; the texture will shimmer at a distance (tools/texpack_bc7.py writes the chain)" % rel)
            for k, v in keys.items():
                if len(v) > 1:
                    dds = [x for x in v if x.lower().endswith(".dds")]
                    if len(dds) > 1 or (not dds):
                        rep.warn("%s: %s all name texture %016x; which one is used is not defined" % (label, ", ".join(v), k))
                    else:
                        rep.info("%s: %s all name texture %016x; the .dds is used" % (label, ", ".join(v), k))
        if base != mod and os.path.isdir(os.path.join(base, "patches")):
            rep.warn("%s: data patches are read from the mod's own patches/ only, not from an option's folder" % os.path.relpath(os.path.join(base, "patches"), mod))
        sd = os.path.join(base, "shaders")
        label = os.path.relpath(sd, mod)
        if os.path.isdir(sd) and not os.path.islink(sd):
            names = {}
            for n in sorted(os.listdir(sd)):
                p = os.path.join(sd, n)
                if not os.path.isfile(p) or os.path.islink(p):
                    continue
                s = shader_file_name(n)
                rel = os.path.join(label, n)
                if not s:
                    rep.warn("%s: ignored by the game: a shader file is vs_<16 hex>.hlsl|.patch or ps_<16 hex>.hlsl|.patch (lower case)" % rel)
                    continue
                n_sh += 1
                names.setdefault((s[0], s[1]), []).append(n)
                if s[2]:
                    check_shader_patch(p, rep, rel)
                elif os.path.getsize(p) == 0:
                    rep.error("%s is empty" % rel)
            for k, v in names.items():
                if len(v) > 1:
                    rep.info("%s: %s name the same shader; the .hlsl wins over the .patch" % (label, ", ".join(v)))
    # -- patches
    layout = DEFAULT_LAYOUT
    if elf:
        try:
            layout = read_elf_layout(elf)
            rep.info("segment table read from %s" % elf)
        except Exception as e:
            rep.warn("%s: %s; using BCUS98125 01.00's table" % (elf, e))
    patches, notes = load_mod_patches(mod)
    pd = os.path.join(mod, "patches")
    if os.path.isdir(pd):
        for n in os.listdir(pd):
            if os.path.isfile(os.path.join(pd, n)) and not n.lower().endswith(".ini") and not n.startswith("."):
                rep.warn("patches/%s: only *.ini files are read" % n)
    for p in patches:
        where = "patches/%s [%s] (line %d)" % (p.file, p.id, p.line)
        if p.err:
            rep.error("%s: %s" % (where, p.err))
            continue
        bad = check_patch(p, layout)
        if bad:
            rep.error("%s: %s" % (where, bad))
            continue
        n_pa += 1
        if p.rodata and first_in_exec(p, layout):
            rep.warn("%s: writes inside the executable segment (rodata = yes): only read-only data takes effect there" % where)
        if not p.guards:
            rep.warn("%s: no `expect` guard: it will write on any version of the game" % where)
        if p.when == "frame" and len(p.writes) > 64:
            rep.warn("%s: %d writes every frame" % (where, len(p.writes)))
    own = sorted((a, a + len(img), p.id) for p in patches if not p.err for op, a, img, ln in p.writes)
    for i in range(len(own)):
        for j in range(i + 1, len(own)):
            if own[j][0] >= own[i][1]:
                break
            if own[i][2] != own[j][2]:
                rep.warn("patches %s and %s write the same bytes (0x%08X): the later one in file order wins" % (own[i][2], own[j][2], own[j][0]))
    # -- Manager-format files and loose files
    roots = [os.path.join(mod, "files")] if os.path.isdir(os.path.join(mod, "files")) else [mod]
    if modular:
        roots = [os.path.join(mod, p) for g in modular for o in g["opts"] for p in o["paths"] if os.path.isdir(os.path.join(mod, p))]
    for root in roots:
        for rel, a in walk_files(root)[0]:
            parts = rel.split("/")
            low = [x.lower() for x in parts]
            shown = os.path.relpath(a, mod)
            pf = next((i for i in range(len(parts) - 2) if low[i] in ("texture_patches", "xpps_patches")), None)
            if pf is not None:
                if pf + 3 != len(parts):
                    rep.warn("%s: a patch file sits exactly at <patch folder>/<target>/<file>; deeper files are not patches" % shown)
                    continue
                if low[pf] == "texture_patches":
                    t = parse_tex_patch_name(parts[-1])
                    if not t or t[1] <= 0 or t[2] <= 0 or not 0 < t[4] <= 16:
                        rep.error("%s: not a texture patch name (data<OFFSET8hex>_..._<W>x<H>_<DXT1|DXT3|DXT5>_m<mips>.dds)" % shown)
                    else:
                        n_mgr += 1
                else:
                    if not parse_xpps_patch_name(parts[-1]):
                        rep.error("%s: not a packed-file patch name (file_<i>_<8 hex>[_offset_<8 hex>].bin)" % shown)
                    else:
                        n_mgr += 1
            elif low[-1].endswith((".xpps", ".xpp")):
                n_mgr += 1
            elif root.endswith("files") and not modular and not low[-1].endswith((".json", ".md", ".txt")):
                n_loose += 1
    if not (n_tex or n_sh or n_pa or n_mgr or n_loose):
        rep.warn("the mod changes nothing yet: no textures, shaders, patches, files or Manager patches (the tab lists it as unusable)")
    rep.info("found: %d texture(s), %d shader file(s), %d data patch(es), %d Manager file(s), %d loose file(s)" % (n_tex, n_sh, n_pa, n_mgr, n_loose))
    # -- clashes with the other mods in the folder
    try:
        mine = kit_claims(mod, modular)
        mods_root = os.path.dirname(mod)
        for other in sorted(os.listdir(mods_root)):
            op = os.path.join(mods_root, other)
            if other.startswith(".") or op == mod or not os.path.isdir(op) or os.path.islink(op):
                continue
            om = None
            if os.path.isfile(os.path.join(op, "modular.json")):
                try:
                    om = read_modular(op, Report())
                except Exception:
                    om = None
            theirs = kit_claims(op, om)
            for kind in ("texture", "shader", "file", "texture patch"):
                for k in sorted(set(mine[kind]) & set(theirs[kind])):
                    rep.warn("clash with %s: %s %s (the one lower in the Mods tab's list wins)" % (other, kind, k))
            for t1, lo1, hi1, n1 in mine["xpps"]:
                for t2, lo2, hi2, n2 in theirs["xpps"]:
                    if t1 == t2 and lo1 < hi2 and lo2 < hi1:
                        rep.warn("clash with %s: %s (%s and %s overlap)" % (other, t1, n1, n2))
            for id1, lo1, hi1 in mine["patch"]:
                for id2, lo2, hi2 in theirs["patch"]:
                    if lo1 < hi2 and lo2 < hi1:
                        rep.warn("clash with %s: patch %s and its %s write the same bytes near 0x%08X" % (other, id1, id2, max(lo1, lo2)))
    except OSError:
        pass
    return rep


def print_report(rep):
    for kind, m in rep.items:
        print("%-5s %s" % (kind, m))
    print("%d error(s), %d warning(s)" % (rep.errors, rep.warnings))


# ---------------------------------------------------------------- pack
def pack(mod, out, mods_dir):
    rep = validate(mod, mods_dir)
    print_report(rep)
    if rep.errors:
        print("modkit: not packed: fix the errors above", file=sys.stderr)
        return 1
    name = os.path.basename(mod.rstrip("/"))
    try:
        ver = str(read_json(os.path.join(mod, "mod.json")).get("version", "")).strip()
    except Exception:
        ver = ""
    ver = re.sub(r"[^A-Za-z0-9._-]", "_", ver)
    out = out or os.path.join(os.path.dirname(mod), "%s%s.zip" % (re.sub(r"\s+", "_", name), "-" + ver if ver else ""))
    files, _ = walk_files(mod)
    left, n = [], 0
    tmp = out + ".tmp"
    with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for rel, a in files:
            if rel.startswith(".") or "/." in rel or ext_of(rel) not in MOD_EXT:
                left.append(rel)
                continue
            zi = zipfile.ZipInfo("%s/%s" % (name, rel), (2026, 1, 1, 0, 0, 0))   # fixed time: the same mod packs to the same bytes
            zi.compress_type = zipfile.ZIP_STORED if ext_of(rel) in ("dds", "png", "jpg", "jpeg", "bik") else zipfile.ZIP_DEFLATED
            zi.external_attr = 0o644 << 16
            with open(a, "rb") as f:
                z.writestr(zi, f.read())
            n += 1
    with zipfile.ZipFile(tmp) as z:
        bad = z.testzip()
    if bad:
        os.remove(tmp)
        print("modkit: the zip failed its CRC check at %s" % bad, file=sys.stderr)
        return 1
    os.replace(tmp, out)
    print("packed %d file(s) into %s (%d bytes)" % (n, out, os.path.getsize(out)))
    if left:
        print("left out (not mod files or hidden): %s" % ", ".join(left[:10]) + (" ..." if len(left) > 10 else ""))
    print("install it: Mods tab > Instalar um mod de um zip (or unzip into mods/)")
    return 0


# ---------------------------------------------------------------- new
README_TMPL = """# {name}

Mod para o inFAMOUS 2 (port PC). / Mod for the inFAMOUS 2 PC port.

## O que tem aqui / What is here

- `textures/`  texturas por hash: `<16 hex>_<w>x<h>.png` ou `.dds` BC7 (veja `modkit.py dump-help`)
- `shaders/`   `vs_<hash>.hlsl|.patch`, `ps_<hash>.hlsl|.patch`
- `patches/`   patches de dados `*.ini` (veja `patches/patches.ini`)
- `files/`     arquivos soltos que espelham o USRDIR do jogo (opcional)

Apague o que nao usar. Teste com `python3 work/tools/modkit.py validate {dirname}`; empacote com
`python3 work/tools/modkit.py pack {dirname}`. Guia / guide: docs/MODDING.md
"""

PATCH_TMPL = """; Patches de dados / Data patches. Guide: docs/MODDING.md
;
; Each [section] is one patch, shown with its own switch in the Mods tab.
;   name, description, author   text for the tab
;   default = on|off             the state before the player picks one (on)
;   apply   = load               once, right after the game's ELF is in memory (default)
;           = after 3000        once, 3000 ms after the game starts running
;           = frame             every ~16 ms, for values the game rewrites
;   rodata  = yes                allow writes inside the executable segment's read-only data
; Lines:
;   be8|be16|be32|be64 0xADDRESS = 123 | 0xFF       big-endian integer
;   bef32|bef64        0xADDRESS = 1.5              big-endian float
;   bytes              0xADDRESS = 3F 80 00 00      raw bytes
;   expect <type> 0xADDRESS = value                 apply only if the game's memory holds this now
; Addresses are guest addresses in main memory (0x00010000-0x0FFFFFFF). The game's CODE is
; recompiled ahead of time: writes into the code segment (0x00010000-0x008C96E7) do nothing
; and the port refuses them. Data and heap addresses work.
;
; [my_patch]
; name = My patch
; description = what it does
; default = on
; apply = load
; expect be32 0x00A00000 = 0x3F800000
; bef32 0x00A00000 = 2.0
"""


def cmd_new(a):
    mods_dir = default_mods_dir(a.mods_dir)
    name = a.name
    if part_problem(name) or any(c in name for c in ";#=[],/"):
        raise SystemExit("modkit: %r cannot be a mod folder name (ASCII only, no ; # = [ ] , /)" % name)
    mod = os.path.join(mods_dir, name)
    if os.path.exists(mod):
        raise SystemExit("modkit: %s already exists" % mod)
    os.makedirs(os.path.join(mod, "textures"))
    os.makedirs(os.path.join(mod, "shaders"))
    os.makedirs(os.path.join(mod, "patches"))
    if a.files:
        os.makedirs(os.path.join(mod, "files"))
    with open(os.path.join(mod, "mod.json"), "w", encoding="utf-8") as f:
        json.dump({"game": "inf2", "name": name, "author": a.author or "", "version": "0.1.0", "description": "Describe your mod here."}, f, indent=2)
        f.write("\n")
    with open(os.path.join(mod, "patches", "patches.ini"), "w", encoding="utf-8") as f:
        f.write(PATCH_TMPL)
    with open(os.path.join(mod, "README.md"), "w", encoding="utf-8") as f:
        f.write(README_TMPL.format(name=name, dirname=name))
    print("created %s" % mod)
    print("next: put files in it, then  modkit.py validate %s  and  modkit.py pack %s" % (name, name))
    return 0


DUMP_HELP = """Dumping what the game draws, to edit it (the port never ships game assets: the dumps are yours).

TEXTURES  (pt-BR: Texturas)
  Mods tab > Remaster > "Exportar texturas"  (or user/settings.ini:  [mod.remaster]  texture_dump = 1 ),
  or for one run:  PS3RECOMP_TEXPACK_DUMP=user/texdump
  Play; every texture the game shows is written once to user/texdump/<16 hex>_<w>x<h>.png
  (RGBA, level 0). Edit/upscale keeping the file name (any size), then either
    - copy them to mods/<your mod>/textures/ (PNG is fine; BC7 .dds uses 4x less VRAM:
      python3 work/port/mods/remaster/tools/texpack_bc7.py <in> <out>), or
    - for yourself only: user/texpack/  (wins over every mod).

SHADERS  (pt-BR: Shaders)
  Mods tab > Remaster > "Exportar shaders"  ([mod.remaster] shader_dump = 1),
  or PS3RECOMP_SHADER_DUMPDIR=user/shader_dump
  Every shader the game builds lands in user/shader_dump/vs_<hash>.hlsl, ps_<hash>.hlsl and index.txt
  (which pass each one belongs to). To change one, put in mods/<your mod>/shaders/ either
    - the whole edited text under the same name (.hlsl), or
    - <same name>.patch with blocks:   @@ find / text / @@ replace / text / @@ end   (first match of each)
  F7 in game rebuilds the shaders whose files changed. A shader's name is the hash of the text the
  decompiler writes: if the port's decompiler changes, an old patch stops matching (it is logged).

Both dumps cost disk and CPU: switch them off when you are done.
"""


def main(argv=None):
    ap = argparse.ArgumentParser(prog="modkit.py", description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    n = sub.add_parser("new", help="create a mod folder from a template")
    n.add_argument("name")
    n.add_argument("--author")
    n.add_argument("--files", action="store_true", help="also make files/ (loose files mirroring USRDIR)")
    n.add_argument("--mods-dir")
    v = sub.add_parser("validate", help="check a mod the way the port reads it")
    v.add_argument("mod")
    v.add_argument("--strict", action="store_true", help="warnings fail too")
    v.add_argument("--elf", help="read the code segment from this ELF (default: BCUS98125 01.00's table)")
    v.add_argument("--mods-dir")
    p = sub.add_parser("pack", help="make a zip the Mods tab can install")
    p.add_argument("mod")
    p.add_argument("-o", "--output")
    p.add_argument("--mods-dir")
    sub.add_parser("dump-help", help="how to dump textures and shaders")
    a = ap.parse_args(argv)
    if a.cmd == "new":
        return cmd_new(a)
    if a.cmd == "dump-help":
        print(DUMP_HELP)
        return 0
    md = default_mods_dir(a.mods_dir)
    mod = resolve_mod(a.mod, md)
    if a.cmd == "validate":
        rep = validate(mod, md, a.elf)
        print_report(rep)
        return 1 if rep.errors or (a.strict and rep.warnings) else 0
    return pack(mod, a.output, md)


if __name__ == "__main__":
    sys.exit(main())
