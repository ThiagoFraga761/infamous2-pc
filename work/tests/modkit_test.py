#!/usr/bin/env python3
"""Tests for work/tools/modkit.py: its copies of the port's rules against the C++ ones (names the loaders take,
the patch text, the zip install's verdict on a packed mod), validate's findings, new, and pack.
Builds work/port/tests/modkit_parity.cpp with c++ and zlib when it can (else those checks are skipped).
  python3 work/tests/modkit_test.py"""
import importlib.util
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = os.path.dirname(HERE)
spec = importlib.util.spec_from_file_location("modkit", os.path.join(WORK, "tools", "modkit.py"))
mk = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mk)

fails = 0


def check(cond, label):
    global fails
    if not cond:
        print("FAIL", label)
        fails += 1


TMP = tempfile.mkdtemp(prefix="modkit_test.")


def build_parity():
    out = os.path.join(TMP, "parity")
    port = os.path.join(WORK, "port")
    r = subprocess.run(["c++", "-std=c++17", "-I", port, os.path.join(port, "modfmt.cpp"), os.path.join(port, "modpatch.cpp"),
                        os.path.join(port, "settings.cpp"), os.path.join(port, "tests", "modkit_parity.cpp"), "-lz", "-o", out],
                       capture_output=True, text=True)
    if r.returncode:
        print("skip C++ parity (build failed):", r.stderr[:300])
        return None
    return out


PARITY = build_parity() if shutil.which("c++") else None


def cpp(kind, path):
    return subprocess.run([PARITY, kind, path], capture_output=True, text=True, check=True).stdout.splitlines()


# ---- names the loaders take
NAMES = [
    "0123456789abcdef_64x64.png", "0123456789ABCDEF.dds", "0123456789abcdef-x.PNG", "0123456789abcdef.jpg", "0123456789abcdef.Png",
    "0123456789abcdeg_1.png", "0123456789abcdefx.png", "123456789abcdef.png", "0123456789abcdef.DDS", "0123456789abcdef_.png",
    "ps_5436b45c32b0505f.patch", "vs_0000000000000001.hlsl", "vs_0000000000000001.HLSL", "xs_0000000000000001.hlsl", "vs_000000000000001.hlsl",
    "ps_5436b45c32b0505f.hlsl.bak", "ps_5436B45C32B0505F.hlsl",
    "data00000100_t_16x16_DXT1_m1.dds", "00ABCDEF_body_512x256_dxt5_m10.DDS", "data00000100_16x16_DXT2_m1.dds", "data00000100_16x16_DXT1_m1.png",
    "nooffset_t_16x16_DXT1_m1.dds", "data00000100_16x16_DXT1_m0.dds", "x_data00000100_t_64x32_DXT3_m3.dds", "00000100_16x16_DXT1_m1.dds",
    "00000100_t_x16_DXT1_m1.dds", "data0000010_t_16x16_DXT1_m1.dds", "a_00000100_b_8x8_8x8_DXT5_m2.dds",
    "file_3_0000AB00.bin", "FILE_12_0000ab00_offset_00000010.bin", "file_3_0000AB0.bin", "file_3_0000AB00_offset_1.bin", "file_x_0000AB00.bin",
    "file_3_0000AB00_offset_00000010", "file_3_0000AB00.BIN", "file__0000AB00.bin", "file_3_0000AB00_offset_00000010x.bin",
]


def pynames(n):
    k = mk.tex_pack_key(n)
    s = mk.shader_file_name(n)
    t = mk.parse_tex_patch_name(n)
    x = mk.parse_xpps_patch_name(n)
    return ("N %s tex=%d:%016x shader=%d:%016x:%d:%d texpatch=%d:%08x:%d:%d:%s:%d xpps=%d:%d:%08x:%d:%08x" % (
        n, k is not None, k or 0, s is not None, s[0] if s else 0, int(s[1]) if s else 0, int(s[2]) if s else 0,
        t is not None, t[0] if t else 0, t[1] if t else 0, t[2] if t else 0, t[3] if t else "", t[4] if t else 0,
        x is not None, x[0] if x else 0, x[1] if x else 0, int(x[2]) if x else 0, x[3] if x else 0))


check(mk.tex_pack_key("0123456789abcdef_64x64.png") == 0x0123456789abcdef, "texture key")
check(mk.shader_file_name("ps_5436b45c32b0505f.patch") == (0x5436b45c32b0505f, True, True), "shader name")
if PARITY:
    nf = os.path.join(TMP, "names.txt")
    open(nf, "w").write("\n".join(NAMES) + "\n")
    want = cpp("names", nf)
    got = [pynames(n) for n in NAMES]
    for w, g in zip(want, got):
        check(w == g, "names parity\n  C++: %s\n  py : %s" % (w, g))

# ---- patch text
PATCH_CASES = [
    "[All]\nname = All types\ndescription = x ; y\nauthor = me\ndefault = off\napply = frame\nbe8 0x00A00000 = 255\nbe8 A00001 = -1\n"
    "be16 0xA00002 = 0x1234\nbe32 0xA00004 = 0xDEADBEEF\nbe32 0xA00008 = -2\nbe64 0xA0000C = 0x0102030405060708\nbef32 0xA00014 = 1.5\n"
    "bef64 0xA00018 = -2.25\nbytes 0xA00020 = 01 0x02 0304 ff  ; tail\nexpect be32 0xA00004 = 0\n",
    "[l]\nbe8 0xA00000 = 1\n[f]\nbe8 0xA00000 = 1\napply = frame\n[d]\nbe8 0xA00000 = 1\napply = after 2500\n[ro]\nbe8 0xA00000 = 1\nrodata = yes\n",
    "[p]\nbe8 0xA00000 = 256\n[ok]\nbe8 0xA00001 = 1\n", "[p]\nbe8 0xA00000 = -129\n[ok]\nbe8 0xA00001 = 1\n",
    "[p]\nbe16 0xA00000 = 65536\n", "[p]\nbe32 0xA00000 = 4294967296\n", "[p]\nbe32 0xA00000 = abc\n", "[p]\nbe32 zz = 1\n",
    "[p]\nbe32 0x1FFFFFFFF = 1\n", "[p]\nbe24 0xA00000 = 1\n", "[p]\nbef32 0xA00000 = 1e99\n", "[p]\nbef32 0xA00000 = inf\n",
    "[p]\nbytes 0xA00000 = 1\n", "[p]\nbytes 0xA00000 = zz\n", "[p]\nappy = frame\nbe8 0xA00000 = 1\n", "[p]\napply = sometimes\nbe8 0xA00000 = 1\n",
    "[p]\napply = after 999999\nbe8 0xA00000 = 1\n", "[p]\ndefault = maybe\nbe8 0xA00000 = 1\n", "[p]\nname = no writes\n",
    "[bad id]\nbe8 0xA00000 = 1\n", "[]\nbe8 0xA00000 = 1\n", "[p]\nthis is not a line\nbe8 0xA00000 = 1\n",
    "[a]\nbe8 0xA00000 = 1\n[A]\nbe8 0xA00000 = 1\n", "be8 0xA00000 = 1\n[a]\nbe8 0xA00000 = 1\n", "﻿[a]\r\nbe8 0xA00000 = 1\r\n",
    "[p]\nbe8 0x = 1\n", "[p]\nbe32 0x00020000 = 1\n", "[p]\nbe64 0x008C96E4 = 1\n", "[p]\nbe8 0x00000000 = 1\n", "[p]\nbe32 0xA00000 = +5\n",
    "[p]\nbe32 0xA00000 = 0x\n", "[p]\nbe8 0xA00000 = -0\n", "[p]\nbef32 0xA00000 = .5\n", "[p]\nbef32 0xA00000 = 1e-3\n", "[p]\nexpect bytes 0xA00000 = 01 02\nbe8 0xA00000 = 1\n",
    "[p]\nBE32 0xA00000 = 1\nApply = AFTER 10\nDefault = No\n", "[p]\napply = after\nbe8 0xA00000 = 1\n", "[p]\nrodata = maybe\nbe8 0xA00000 = 1\n",
]


def pypatch(text):
    out = []
    for p in mk.parse_patch_text(text)[0]:
        w = "".join("%s:%08x:%s;" % (op, a, img.hex()) for op, a, img, ln in p.writes)
        g = "".join("%08x:%s;" % (a, img.hex()) for a, img, ln in p.guards)
        chk = 1 if (p.err or mk.check_patch(p, mk.DEFAULT_LAYOUT)) else 0
        out.append("P id=%s err=%d when=%s delay=%d rodata=%d def=%d writes=%s guards=%s check=%d" % (
            p.id, 1 if p.err else 0, p.when, p.delay, int(p.rodata), int(p.def_on), w, g, chk))
    return out


if PARITY:
    for i, text in enumerate(PATCH_CASES):
        pf = os.path.join(TMP, "p%d.ini" % i)
        open(pf, "w", encoding="utf-8", newline="").write(text)
        want = cpp("patch", pf)
        got = pypatch(text)
        # C++ reports check= only for parse-valid patches; py folds parse errors into check=1
        want = [x.rsplit(" check=", 1)[0] + " check=%d" % (1 if " err=1 " in x or x.endswith("check=1") else 0) for x in want]
        check(want == got, "patch parity case %d: %r\n  C++: %s\n  py : %s" % (i, text[:60], want, got))

# ---- validate / new / pack on real folders
MODS = os.path.join(TMP, "mods")
os.makedirs(MODS)


def png(w, h):
    def chunk(t, d):
        import zlib
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    import zlib
    raw = b"".join(b"\x00" + b"\xff\x00\x00\xff" * w for _ in range(h))
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")


def dds(w, h, dxgi=98, mips=1):
    hdr = bytearray(148)
    hdr[0:4] = b"DDS "
    struct.pack_into("<I", hdr, 4, 124)
    struct.pack_into("<I", hdr, 8, 0x1007 | (0x20000 if mips > 1 else 0))
    struct.pack_into("<II", hdr, 12, h, w)
    struct.pack_into("<I", hdr, 28, mips)
    hdr[84:88] = b"DX10"
    struct.pack_into("<IIII", hdr, 128, dxgi, 3, 0, 1)
    body = 0
    lw, lh = w, h
    for _ in range(mips):
        body += ((lw + 3) // 4) * 16 * ((lh + 3) // 4)
        lw, lh = max(1, lw // 2), max(1, lh // 2)
    return bytes(hdr) + b"\0" * body


def put(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data if isinstance(data, bytes) else data.encode())


def msgs(rep, kind):
    return [m for k, m in rep.items if k == kind]


def has(rep, kind, needle):
    return any(needle in m for m in msgs(rep, kind))


g = os.path.join(MODS, "Good")
put(g + "/mod.json", '{"game":"inf2","name":"Good","version":"1.0", /* c */ }')
put(g + "/textures/0123456789abcdef_8x8.png", png(8, 8))
put(g + "/textures/00000000000000aa.dds", dds(16, 16, mips=5))
put(g + "/shaders/ps_5436b45c32b0505f.patch", "@@ find\nfoo\n@@ replace\nbar\n@@ end\n")
put(g + "/patches/patches.ini", "[a]\nname = A\nexpect be32 0x00A00000 = 0\nbef32 0x00A00000 = 2.0\n")
rep = mk.validate(g, MODS)
check(rep.errors == 0 and rep.warnings == 0, "good mod: %r" % rep.items)
check(has(rep, "info", "2 texture(s), 1 shader file(s), 1 data patch(es)"), "good mod counts")

b = os.path.join(MODS, "Bad")
put(b + "/mod.json", '{"game":"inf1","name":"Bad"}')
put(b + "/textures/0123456789abcdef.png", b"not a png at all")
put(b + "/textures/00000000000000aa.dds", dds(16, 16, dxgi=71))
put(b + "/textures/00000000000000bb.dds", dds(16, 16))
put(b + "/textures/notes.png", png(4, 4))
put(b + "/shaders/vs_0000000000000001.patch", "@@ find\nx\n")
put(b + "/shaders/vs_0000000000000002.patch", "just text")
put(b + "/shaders/ps_0000000000000003.hlsl", "")
put(b + "/patches/p.ini", "[code]\nbe32 0x00020000 = 1\n[typo]\nbe32 0xZZ = 1\n[ok]\nbe8 0xA00000 = 1\n")
put(b + "/files/run.sh", "#!/bin/sh")
put(b + "/files/cole.xpps", b"X")
put(b + "/files/texture_patches/cole.xpps/bad_name.dds", b"x")
put(b + "/files/xpps_patches/cole.xpps/file_x.bin", b"x")
put(b + "/files/Café.xpps", b"x")
rep = mk.validate(b, MODS)
for needle in ['"game" must be "inf2"', "not a valid PNG", "DXGI format 71", "no `@@ replace`" if False else "has no `@@ replace`",
               "no `@@ find` / `@@ replace`", "is empty", "inside the executable segment", "unknown line", "a program file (.sh)",
               "not a texture patch name", "not a packed-file patch name", "outside plain ASCII"]:
    check(has(rep, "ERROR", needle), "bad mod error: %s" % needle)
check(has(rep, "warn", "ignored by the game: a texture's name") and has(rep, "warn", "one mip level only"), "bad mod warnings")
check(rep.errors >= 11, "bad mod error count %d" % rep.errors)

# no mod.json / folder name / big picture
n = os.path.join(MODS, "NoJson")
put(n + "/textures/0123456789abcdef.png", png(2, 2))
check(has(mk.validate(n, MODS), "ERROR", "no mod.json"), "no mod.json")
check(has(mk.validate(os.path.join(MODS, "Good"), MODS), "info", "found:"), "report")

# modular mod: option folders hold the kit
m = os.path.join(MODS, "Modular")
put(m + "/mod.json", '{"game":"inf2","name":"Modular"}')
put(m + "/modular.json", '{"groups":[{"id":"c","type":"dropdown","options":[{"id":"a","paths":["opt/a"]},{"id":"b","paths":["opt/b"]},{"id":"x","paths":["../out"]},{"id":"gone","paths":["opt/none"]}]}]}')
put(m + "/opt/a/textures/0123456789abcdef.png", png(2, 2))
put(m + "/opt/b/patches/p.ini", "[p]\nexpect be8 0xA00000 = 0\nbe8 0xA00000 = 1\n")
rep = mk.validate(m, MODS)
check(has(rep, "ERROR", "paths stay inside the mod") and has(rep, "warn", "does not exist"), "modular paths")
check(has(rep, "info", "1 texture(s), 0 shader file(s), 0 data patch(es)") and has(rep, "warn", "not from an option"), "modular counts")

# clashes between mods: Good and Dup both name texture 0123456789abcdef and write the same bytes
d = os.path.join(MODS, "Dup")
put(d + "/mod.json", '{"game":"inf2","name":"Dup","version":"1"}')
put(d + "/textures/0123456789ABCDEF_x.png", png(2, 2))
put(d + "/patches/p.ini", "[a]\nexpect be32 0x00A00000 = 0\nbe8 0x00A00001 = 9\n")
put(d + "/files/xpps_patches/z.xpps/file_1_00000200_offset_00000000.bin", b"a" * 16)
put(g + "/files/xpps_patches/z.xpps/file_1_00000200_offset_00000008.bin", b"b" * 16)
rep = mk.validate(d, MODS)
check(has(rep, "warn", "clash with Good: texture 0123456789abcdef"), "texture clash")
check(has(rep, "warn", "clash with Good: patch a"), "patch clash")
check(has(rep, "warn", "clash with Good: z.xpps packed file 1"), "xpps clash")
shutil.rmtree(os.path.join(g, "files"))

# --strict and exit codes through main()
check(mk.main(["validate", g, "--mods-dir", MODS]) == 0, "exit 0")
check(mk.main(["validate", b, "--mods-dir", MODS]) == 1, "exit 1 on errors")
check(mk.main(["validate", d, "--strict", "--mods-dir", MODS]) == 1, "strict fails on warnings")

# new -> validate (nothing in it yet: warns, no error) -> fill -> pack -> the C++ zip check takes it
check(mk.main(["new", "My Mod", "--author", "me", "--files", "--mods-dir", MODS]) == 0, "new")
nm = os.path.join(MODS, "My Mod")
rep = mk.validate(nm, MODS)
check(rep.errors == 0 and has(rep, "warn", "changes nothing yet"), "new template validates: %r" % rep.items)
pj = json.load(open(nm + "/mod.json"))
check(pj["game"] == "inf2" and pj["name"] == "My Mod" and pj["author"] == "me", "new mod.json")
check(os.path.isdir(nm + "/files") and os.path.isfile(nm + "/patches/patches.ini") and os.path.isfile(nm + "/README.md"), "new layout")
check(mk.parse_patch_text(open(nm + "/patches/patches.ini").read())[0] == [], "the template's patches are all commented out")
try:
    mk.main(["new", "My Mod", "--mods-dir", MODS])
    check(False, "new refuses an existing folder")
except SystemExit:
    pass
try:
    mk.main(["new", "bad;name", "--mods-dir", MODS])
    check(False, "new refuses a bad name")
except SystemExit:
    pass

put(nm + "/textures/0123456789abcdef_8x8.png", png(8, 8))
put(nm + "/textures/00000000000000aa.dds", dds(16, 16, mips=5))
put(nm + "/shaders/vs_0000000000000001.hlsl", "float4 main() { return 0; }")
put(nm + "/patches/more.ini", "[p]\nexpect be32 0x00A00000 = 0\nbe32 0x00A00000 = 1\n")
put(nm + "/files/movies/v.bik", b"BIK")
put(nm + "/files/tool.py", b"print(1)")
check(mk.main(["pack", "My Mod", "--mods-dir", MODS]) == 1, "pack refuses a mod with a program in it")
os.remove(nm + "/files/tool.py")
put(nm + "/notes.psd", b"left out")
put(nm + "/.hidden", b"left out")
zp = os.path.join(TMP, "my.zip")
check(mk.main(["pack", "My Mod", "-o", zp, "--mods-dir", MODS]) == 0, "pack")
with zipfile.ZipFile(zp) as z:
    names = sorted(z.namelist())
    check(z.testzip() is None, "zip crc")
check("My Mod/mod.json" in names and "My Mod/textures/00000000000000aa.dds" in names and "My Mod/files/movies/v.bik" in names, "zip has the kit: %r" % names)
check(not any("psd" in x or "hidden" in x for x in names), "zip leaves out non-mod and hidden files")
zp2 = os.path.join(TMP, "my2.zip")
mk.main(["pack", "My Mod", "-o", zp2, "--mods-dir", MODS])
check(open(zp, "rb").read() == open(zp2, "rb").read(), "pack is reproducible")
if PARITY:
    z = cpp("zip", zp)[0]
    check("ok=1" in z and "folder=My Mod" in z and "files=%d" % len(names) in z, "the Mods tab's zip install takes it: %s" % z)

shutil.rmtree(TMP, ignore_errors=True)
print("modkit_test: %s" % ("%d FAILED" % fails if fails else "all passed"))
sys.exit(1 if fails else 0)
