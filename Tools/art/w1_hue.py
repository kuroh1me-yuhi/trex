# -*- coding: utf-8 -*-
"""W1: 树卡/草地颜色与「绿色树冠 vs 黑色尖塔」的量尺。

对一张截图的一个水平带（默认画面中间 25-75 %，也就是树冠通常所在的位置）统计：
  * 绿色占比 = 饱和度 > 0.15 且色相在 70-160 度之间的像素占该带的比例
  * 健康绿占比 = 色相 90-130 度（用户要求的 tint 区间）
  * 暗像素占比 = 线性亮度 < 0.06 的像素比例（黑塔/黑尖塔的代理指标）
  * 绿像素中位色相

用法：
  python Tools/art/w1_hue.py label=path [label=path ...] [--band 0.25 0.75] [--md out.md]
"""
import argparse
import os

import numpy as np
from PIL import Image


def srgb_to_linear(a):
    a = np.asarray(a, dtype=np.float64)
    return np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)


def hsv(rgb):
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    mx = np.max(rgb, axis=-1)
    mn = np.min(rgb, axis=-1)
    d = mx - mn
    sat = np.where(mx > 1e-8, d / np.maximum(mx, 1e-8), 0.0)
    hue = np.zeros_like(mx)
    nz = d > 1e-8
    rm = nz & (mx == r)
    gm = nz & (mx == g)
    bm = nz & (mx == b)
    hue[rm] = (60.0 * ((g[rm] - b[rm]) / d[rm])) % 360.0
    hue[gm] = 60.0 * ((b[gm] - r[gm]) / d[gm]) + 120.0
    hue[bm] = 60.0 * ((r[bm] - g[bm]) / d[bm]) + 240.0
    return hue, sat, mx


def measure(path, lo, hi):
    img = Image.open(path).convert("RGB")
    a = np.asarray(img, dtype=np.float64) / 255.0
    h = a.shape[0]
    band = a[int(h * lo):int(h * hi), :, :]
    hue, sat, val = hsv(band)
    lin = srgb_to_linear(band)
    lum = 0.2126 * lin[..., 0] + 0.7152 * lin[..., 1] + 0.0722 * lin[..., 2]
    green = (sat > 0.15) & (val > 0.10) & (hue >= 70.0) & (hue <= 160.0)
    healthy = green & (hue >= 90.0) & (hue <= 130.0)
    dark = lum < 0.06
    total = float(band.shape[0] * band.shape[1])
    gh = hue[green]
    return {
        "file": path,
        "pixels": int(total),
        "green_pct": 100.0 * float(green.sum()) / total,
        "healthy_green_pct": 100.0 * float(healthy.sum()) / total,
        "dark_pct": 100.0 * float(dark.sum()) / total,
        "green_median_hue": float(np.median(gh)) if gh.size else float("nan"),
        "median_lum": float(np.median(lum)),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("pairs", nargs="+", help="label=path")
    ap.add_argument("--band", nargs=2, type=float, default=[0.25, 0.75])
    ap.add_argument("--md", default=None)
    args = ap.parse_args()

    rows = []
    for pair in args.pairs:
        label, _, path = pair.partition("=")
        if not os.path.isfile(path):
            rows.append({"label": label, "file": path, "missing": True})
            continue
        row = measure(path, args.band[0], args.band[1])
        row["label"] = label
        rows.append(row)

    lines = ["| 图 | 绿色占比 % | 健康绿(90-130°) % | 暗像素 % | 绿中位色相 |", "|---|---|---|---|---|"]
    for r in rows:
        if r.get("missing"):
            lines.append("| %s | (missing) | | | |" % r["label"])
            continue
        lines.append("| %s | %.1f | %.1f | %.1f | %.1f |" % (
            r["label"], r["green_pct"], r["healthy_green_pct"], r["dark_pct"],
            r["green_median_hue"]))
    text = "\n".join(lines)
    print(text)
    for r in rows:
        if not r.get("missing"):
            print("[w1hue] %-28s green=%.1f healthy=%.1f dark=%.1f hue=%.1f" % (
                r["label"], r["green_pct"], r["healthy_green_pct"], r["dark_pct"],
                r["green_median_hue"]))
    if args.md:
        os.makedirs(os.path.dirname(args.md), exist_ok=True)
        with open(args.md, "w", encoding="utf-8") as fh:
            fh.write(text + "\n")


if __name__ == "__main__":
    main()
