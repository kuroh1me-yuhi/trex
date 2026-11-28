#!/usr/bin/env python3
"""Zelda-style visual scorer.

Measures a screenshot against the BotW art-direction targets agreed for this
project. Read-only: it only inspects PNGs, never touches the project.

Usage:
    python zelda_check.py <image.png> [more.png ...]
    python zelda_check.py --dir build/e3

Output: one JSON line per image plus a markdown table.
"""
import argparse
import glob
import json
import os
import sys

import numpy as np
from PIL import Image

LUM = np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)


def load(path):
    img = Image.open(path).convert("RGB")
    a = np.asarray(img).astype(np.float32) / 255.0
    return a


def rgb_to_hsv(a):
    mx = a.max(axis=2)
    mn = a.min(axis=2)
    d = mx - mn
    sat = np.where(mx > 1e-6, d / np.maximum(mx, 1e-6), 0.0)
    r, g, b = a[..., 0], a[..., 1], a[..., 2]
    hue = np.zeros_like(mx)
    m = d > 1e-6
    idx = m & (mx == r)
    hue[idx] = ((g[idx] - b[idx]) / d[idx]) % 6.0
    idx = m & (mx == g)
    hue[idx] = (b[idx] - r[idx]) / d[idx] + 2.0
    idx = m & (mx == b)
    hue[idx] = (r[idx] - g[idx]) / d[idx] + 4.0
    hue = hue * 60.0
    return hue, sat, mx


def band(a, y0, y1):
    return a[int(a.shape[0] * y0):int(a.shape[0] * y1)]


def score(path, horizon_hint=None):
    a = load(path)
    h, w = a.shape[:2]
    lum = a @ LUM
    hue, sat, val = rgb_to_hsv(a)

    sky = band(a, 0.02, 0.30)
    sky_h, sky_s, sky_v = rgb_to_hsv(sky)
    mid = band(lum, 0.55, 0.75).mean()
    bot = band(lum, 0.80, 0.98).mean()
    top = band(lum, 0.02, 0.30).mean()

    rows = lum.mean(axis=1)
    d = np.abs(np.diff(rows))
    seam_row = int(np.argmax(d))
    seam_jump = float(d[seam_row])

    ground = a[int(h * 0.45):]
    glum = lum[int(h * 0.45):]
    gsat = (ground.max(axis=2) - ground.min(axis=2))
    white = float(((glum > 0.86) & (gsat < 0.10)).mean() * 100.0)

    gh, gs, gv = rgb_to_hsv(ground)
    green = float(((gh > 70) & (gh < 170) & (gs > 0.18)).mean() * 100.0)

    # coarse colour clusters on the ground (16 bins of hue x 4 of value)
    ok = glum > 0.02
    bins = np.zeros((12, 4), dtype=np.float64)
    hh = np.clip((gh[ok] / 30.0).astype(int), 0, 11)
    vv = np.clip((gv[ok] * 4).astype(int), 0, 3)
    np.add.at(bins, (hh, vv), 1.0)
    total = bins.sum()
    shares = np.sort(bins.ravel() / max(total, 1))[::-1]
    dominant = float(shares[0] * 100.0)
    clusters = int((shares * 100.0 >= 10.0).sum())

    sat_mean = float((sat * (lum > 0.05)).sum() / max((lum > 0.05).sum(), 1))

    return {
        "file": os.path.basename(path),
        "sky_hue": round(float(np.median(sky_h[np.median(sky_v, axis=1) > 0.2]))
                         if np.any(np.median(sky_v, axis=1) > 0.2) else -1, 1),
        "sky_sat": round(float(np.median(sky_s)), 3),
        "sky_lum_top": round(float(top), 3),
        "lum_mid": round(float(mid), 3),
        "lum_bot": round(float(bot), 3),
        "horizon_band_delta": round(float(top - mid), 3),
        "seam_row": seam_row,
        "seam_jump": round(seam_jump, 4),
        "water_white_pct": round(white, 2),
        "green_pct": round(green, 1),
        "sat_mean": round(sat_mean, 3),
        "dominant_bin_pct": round(dominant, 1),
        "color_clusters": clusters,
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("images", nargs="*")
    ap.add_argument("--dir", default=None)
    ap.add_argument("--json", default=None)
    args = ap.parse_args()

    files = list(args.images)
    if args.dir:
        files += sorted(glob.glob(os.path.join(args.dir, "*.png")))
    if not files:
        print("no images", file=sys.stderr)
        return 2

    rows = [score(f) for f in files]
    for r in rows:
        print(json.dumps(r, ensure_ascii=False))

    keys = ["sky_hue", "sky_sat", "sky_lum_top", "lum_mid", "lum_bot",
            "seam_jump", "water_white_pct", "green_pct", "sat_mean",
            "color_clusters"]
    print("\n| file | " + " | ".join(keys) + " |")
    print("|" + "---|" * (len(keys) + 1))
    for r in rows:
        print("| " + r["file"] + " | " + " | ".join(str(r[k]) for k in keys) + " |")

    if args.json:
        with open(args.json, "w", encoding="utf-8") as fh:
            json.dump(rows, fh, ensure_ascii=False, indent=2)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
