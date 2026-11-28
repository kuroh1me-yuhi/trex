# -*- coding: utf-8 -*-
"""W0 Flat · 拼对比图：上 flat / 下 realistic，带标签与统计行。"""
import json
import os

import numpy as np
from PIL import Image, ImageDraw


def stats(path):
    a = np.asarray(Image.open(path).convert("RGB")).astype(np.float32) / 255.0
    lum = 0.2126 * a[:, :, 0] + 0.7152 * a[:, :, 1] + 0.0722 * a[:, :, 2]
    mx, mn = a.max(axis=2), a.min(axis=2)
    sat = np.where(mx > 1e-5, (mx - mn) / np.maximum(mx, 1e-5), 0.0)
    return sat.mean(), int(np.unique(np.round(lum * 255).astype(np.int32)).size)


def sheet(name, flat, real, out):
    imf = Image.open(flat).convert("RGB")
    imr = Image.open(real).convert("RGB")
    w, h = imf.size
    bar = 34
    canvas = Image.new("RGB", (w, h * 2 + bar * 2), (18, 18, 20))
    d = ImageDraw.Draw(canvas)
    sf, uf = stats(flat)
    sr, ur = stats(real)
    d.text((12, 10), "FLAT      sat=%.3f  luma-levels=%d" % (sf, uf), fill=(255, 220, 120))
    canvas.paste(imf, (0, bar))
    d.text((12, bar + h + 10), "REALISTIC sat=%.3f  luma-levels=%d" % (sr, ur), fill=(160, 220, 255))
    canvas.paste(imr, (0, bar * 2 + h))
    canvas.save(out)
    print("wrote %s (%dx%d)" % (out, canvas.size[0], canvas.size[1]))


if __name__ == "__main__":
    base = "build/w0"
    for n in ("ground_grass_2m", "ground_grass_30m", "ground_grass_wide"):
        f = os.path.join(base, "grass_flat_%s.png" % n)
        r = os.path.join(base, "grass_real_%s.png" % n)
        if os.path.exists(f) and os.path.exists(r):
            sheet(n, f, r, os.path.join(base, "compare_%s.png" % n))
