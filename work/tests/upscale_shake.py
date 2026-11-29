#!/usr/bin/env python3
"""Shake numbers for work/tests/upscale_shake.sh: the shots (PPM) taken between t0 and t1 (file mtime,
s since the epoch), with the camera still. Prints, over the picture without its borders (HUD corners
and the minimap are cut):
  diff    mean |shot n - shot n-1| (0..255), all pixels
  edge    the same over the pixels with the most detail (top 10% by gradient), where jitter shake shows
  tstd    per-pixel standard deviation over the whole window, mean (0..255)
  shift   the sub-pixel offset between consecutive shots by phase correlation, mean |dx|, |dy| in output px
With --motion (a camera turn): the turn's step between consecutive shots (phase correlation, output px)
and how unevenly it goes -- jerk, the mean |step n - step n-1| -- which is the shake while moving. The
frame numbers in the names give the frames between shots, so steps are per frame.
"""
import os, sys
import numpy as np
from PIL import Image

motion = sys.argv[1] == '--motion'
if motion: del sys.argv[1]
d, t0, t1 = sys.argv[1], float(sys.argv[2]), float(sys.argv[3])
fs = sorted(f for f in os.listdir(d) if f.endswith('.ppm'))
fs = [f for f in fs if t0 <= os.path.getmtime(os.path.join(d, f)) <= t1]
if len(fs) < 3:
    print(f"shake: only {len(fs)} shots in the window"); sys.exit(1)
ims = []
for f in fs:
    a = np.asarray(Image.open(os.path.join(d, f)).convert('L'), dtype=np.float32)
    h, w = a.shape
    ims.append(a[h // 8: h - h // 4, w // 8: w - w // 8])   # no HUD corners, no minimap (bottom)
st = np.stack(ims)
gy, gx = np.gradient(st.mean(0))
g = np.hypot(gx, gy)
edge = g >= np.quantile(g, 0.9)
dif = np.abs(np.diff(st, axis=0))

def shift(a, b):
    A, B = np.fft.fft2(a - a.mean()), np.fft.fft2(b - b.mean())
    r = np.fft.ifft2(A * np.conj(B) / (np.abs(A * np.conj(B)) + 1e-6)).real
    y, x = np.unravel_index(np.argmax(r), r.shape)
    def sub(c, m, n):   # parabolic peak
        l, cc, rr = c[(m - 1) % n], c[m], c[(m + 1) % n]
        den = l - 2 * cc + rr
        return m + (0.5 * (l - rr) / den if den else 0.0)
    sx = sub(r[y, :], x, r.shape[1]); sy = sub(r[:, x], y, r.shape[0])
    if sx > r.shape[1] / 2: sx -= r.shape[1]
    if sy > r.shape[0] / 2: sy -= r.shape[0]
    return sx, sy

sh = np.array([shift(st[i], st[i - 1]) for i in range(1, len(st))])
if motion:
    fr = np.array([int(f[5:11]) for f in fs], dtype=np.float64)
    step = sh / np.diff(fr)[:, None]           # px per frame
    jerk = np.abs(np.diff(step, axis=0))
    rel = jerk.mean(0) / np.maximum(np.abs(step).mean(0), 1e-6)
    print(f"motion: {len(fs)} shots, step dx {step[:, 0].mean():.2f} dy {step[:, 1].mean():.2f} px/frame, "
          f"jerk dx {jerk[:, 0].mean():.3f} dy {jerk[:, 1].mean():.3f} px/frame ({100 * rel[0]:.1f}% of the step), "
          f"residual diff after the shift {dif.mean():.3f}")
    sys.exit(0)
print(f"shake: {len(fs)} shots ({fs[0][5:11]}..{fs[-1][5:11]}), size {st.shape[2]}x{st.shape[1]}")
print(f"shake: diff {dif.mean():.3f}  edge {dif[:, edge].mean():.3f}  tstd {st.std(0).mean():.3f}  "
      f"shift |dx| {np.abs(sh[:, 0]).mean():.3f} |dy| {np.abs(sh[:, 1]).mean():.3f} px (max {np.abs(sh).max():.3f})")
