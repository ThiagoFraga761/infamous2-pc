#!/usr/bin/env python3
"""Turn a texture pack's PNGs into BC7 .dds files with their mips (docs/REMASTER.md).

    texpack_bc7.py <pack folder> [--bc7enc PATH] [--quality 0..4] [--keep-png]

Each <16 hex>*.png becomes <same name>.dds beside it: a DX10 DDS (DXGI 98,
BC7_UNORM) holding the full mip chain, each level a 2x2 box average of the
one above (what the port does for a PNG), each encoded by bc7enc
(github.com/richgel999/bc7enc_rdo, built by the player). The port loads the
.dds when both exist; --keep-png leaves the PNG, otherwise it is removed once
its .dds is written. A .dds newer than its PNG is skipped.
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile

from PIL import Image

HEX = set("0123456789abcdefABCDEF")


def pack_name(n):
    return len(n) >= 20 and all(c in HEX for c in n[:16]) and n[16:17] in ("_", ".", "-") \
        and n.lower().endswith(".png")


def mips(img):
    out = [img]
    while out[-1].width > 1 or out[-1].height > 1:
        p = out[-1]
        out.append(p.resize((max(1, p.width // 2), max(1, p.height // 2)), Image.BOX))
    return out


def encode_level(bc7enc, img, quality, tmp):
    src = os.path.join(tmp, "l.png")
    dst = os.path.join(tmp, "l.dds")
    # bc7enc wants at least one 4x4 block: pad a smaller level by repeating its edge
    if img.width < 4 or img.height < 4:
        pad = Image.new("RGBA", (max(4, img.width), max(4, img.height)))
        pad.paste(img.resize(pad.size, Image.NEAREST))
        img = pad
    img.save(src)
    r = subprocess.run([bc7enc, f"-u{quality}", "-f", src, dst], check=False, cwd=tmp,
                       stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    if r.returncode or not os.path.exists(dst):
        raise RuntimeError(f"bc7enc failed: {r.stderr.strip()[-200:]}")
    with open(dst, "rb") as f:
        data = f.read()
    if data[:4] != b"DDS " or data[84:88] != b"DX10":
        raise RuntimeError("bc7enc did not write a DX10 DDS")
    return data[148:]


def header(w, h, levels, top_bytes):
    # DDSD_CAPS|HEIGHT|WIDTH|PIXELFORMAT|MIPMAPCOUNT|LINEARSIZE
    flags = 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000 | 0x80000
    pf = struct.pack("<II4s5I", 32, 0x4, b"DX10", 0, 0, 0, 0, 0)
    caps = 0x1000 | 0x8 | 0x400000          # TEXTURE | COMPLEX | MIPMAP
    hdr = struct.pack("<4sIIIIIII44x", b"DDS ", 124, flags, h, w, top_bytes, 0, levels) + pf + \
        struct.pack("<IIII4x", caps, 0, 0, 0)
    dx10 = struct.pack("<IIIII", 98, 3, 0, 1, 0)   # BC7_UNORM, TEXTURE2D, misc, array 1, alpha unknown
    assert len(hdr) == 128 and len(dx10) == 20
    return hdr + dx10


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("folder")
    ap.add_argument("--bc7enc", default=shutil.which("bc7enc") or os.path.expanduser("~/tools/bc7enc_rdo/build/bc7enc"))
    ap.add_argument("--quality", type=int, default=4)
    ap.add_argument("--keep-png", action="store_true")
    a = ap.parse_args()
    if not os.path.isfile(a.bc7enc):
        sys.exit(f"no bc7enc at {a.bc7enc} (build github.com/richgel999/bc7enc_rdo, or --bc7enc)")
    done = skipped = 0
    with tempfile.TemporaryDirectory() as tmp:
        for n in sorted(os.listdir(a.folder)):
            if not pack_name(n):
                continue
            png = os.path.join(a.folder, n)
            dds = png[:-4] + ".dds"
            if os.path.exists(dds) and os.path.getmtime(dds) >= os.path.getmtime(png):
                skipped += 1
                continue
            img = Image.open(png).convert("RGBA")
            levels = mips(img)
            blobs = []
            for lv in levels:
                blob = encode_level(a.bc7enc, lv, a.quality, tmp)
                need = ((lv.width + 3) // 4) * ((lv.height + 3) // 4) * 16
                if len(blob) < need:
                    raise RuntimeError(f"{n}: level {lv.size} came back short")
                blobs.append(blob[:need])
            with open(dds + ".tmp", "wb") as f:
                f.write(header(img.width, img.height, len(levels), len(blobs[0])))
                f.writelines(blobs)
            os.replace(dds + ".tmp", dds)
            if not a.keep_png:
                os.remove(png)
            done += 1
            print(f"{n}: {img.width}x{img.height}, {len(levels)} levels, {os.path.getsize(dds) // 1024} KB")
    print(f"{done} encoded, {skipped} up to date")


if __name__ == "__main__":
    main()
