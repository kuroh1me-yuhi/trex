"""E2d: per-screenshot colour statistics (sky vs ground), used for the before/after table.

For every image, two regions of interest are measured:
  sky    = top 1/3 of the frame
  ground = bottom 2/3 of the frame
and for each region the tool reports mean RGB, HSV saturation / hue, and luminance
percentiles (Rec.709 on sRGB-decoded values, 0..1 linear).

This is the measuring stick for E2d task 2 ("time-of-day grading"): the sky main hue must land
in 20-35 deg with saturation <= 0.55, and the noon ground median luminance in 0.35-0.50.

Usage:
  python Tools/art/_e3_color_stats.py label=path [label=path ...] \
      [--out build/e2d/color_stats.json] [--md build/e2d/color_stats.md]
  python Tools/art/_e3_color_stats.py --dir build/e2d/before            # every *.png in a dir
"""
import argparse
import json
import math
import os
import sys

import numpy as np
from PIL import Image

SKY_FRACTION = 1.0 / 3.0


def srgb_to_linear(a):
    a = np.asarray(a, dtype=np.float64)
    return np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)


def rgb_to_hsv_01(rgb):
    """rgb: (...,3) in 0..1 -> (hue deg, sat, val) arrays."""
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    mx = np.max(rgb, axis=-1)
    mn = np.min(rgb, axis=-1)
    delta = mx - mn
    sat = np.where(mx > 1e-8, delta / np.maximum(mx, 1e-8), 0.0)
    hue = np.zeros_like(mx)
    safe = delta > 1e-8
    rmask = safe & (mx == r)
    gmask = safe & (mx == g) & ~rmask
    bmask = safe & (mx == b) & ~rmask & ~gmask
    hue[rmask] = (60.0 * ((g[rmask] - b[rmask]) / delta[rmask])) % 360.0
    hue[gmask] = 60.0 * ((b[gmask] - r[gmask]) / delta[gmask]) + 120.0
    hue[bmask] = 60.0 * ((r[bmask] - g[bmask]) / delta[bmask]) + 240.0
    return hue, sat, mx


def circular_mean_hue(hue, weight):
    if weight.sum() <= 1e-9:
        return float("nan")
    rad = np.deg2rad(hue)
    x = float((np.cos(rad) * weight).sum())
    y = float((np.sin(rad) * weight).sum())
    return float(math.degrees(math.atan2(y, x)) % 360.0)


def region_stats(rgb255):
    rgb = rgb255.astype(np.float64) / 255.0
    lin = srgb_to_linear(rgb)
    lum = lin[..., 0] * 0.2126 + lin[..., 1] * 0.7152 + lin[..., 2] * 0.0722
    hue, sat, val = rgb_to_hsv_01(rgb)
    # hue statistics only over pixels that actually have colour (saturation-weighted)
    weight = sat.reshape(-1)
    hue_mean = circular_mean_hue(hue.reshape(-1), weight)
    pct = {p: float(np.percentile(lum, p)) for p in (5, 25, 50, 75, 95)}
    return {
        "mean_rgb_255": [float(rgb255[..., i].mean()) for i in range(3)],
        "mean_rgb_01": [float(rgb[..., i].mean()) for i in range(3)],
        "linear_rgb_01": [float(lin[..., i].mean()) for i in range(3)],
        "hue_deg_satweighted": hue_mean,
        "sat_mean": float(sat.mean()),
        "sat_p50": float(np.percentile(sat, 50)),
        "sat_p95": float(np.percentile(sat, 95)),
        "val_p50": float(np.percentile(val, 50)),
        "luminance_p05": pct[5],
        "luminance_p25": pct[25],
        "luminance_p50": pct[50],
        "luminance_p75": pct[75],
        "luminance_p95": pct[95],
        "luminance_mean": float(lum.mean()),
        "pixels": int(lum.size),
    }


def measure(path):
    img = Image.open(path).convert("RGB")
    arr = np.asarray(img)
    h = arr.shape[0]
    cut = int(round(h * SKY_FRACTION))
    return {
        "path": path,
        "size": [int(arr.shape[1]), int(arr.shape[0])],
        "sky": region_stats(arr[:cut]),
        "ground": region_stats(arr[cut:]),
    }


def fmt_row(label, data):
    sky, ground = data["sky"], data["ground"]
    return ("| {label} | {s_rgb} | {s_hue:.0f} | {s_sat:.2f} | {s_lum:.2f} "
            "| {g_rgb} | {g_hue:.0f} | {g_sat:.2f} | {g_med:.2f} |").format(
        label=label,
        s_rgb="/".join("%.0f" % v for v in sky["mean_rgb_255"]),
        s_hue=sky["hue_deg_satweighted"],
        s_sat=sky["sat_mean"],
        s_lum=sky["luminance_p50"],
        g_rgb="/".join("%.0f" % v for v in ground["mean_rgb_255"]),
        g_hue=ground["hue_deg_satweighted"],
        g_sat=ground["sat_mean"],
        g_med=ground["luminance_p50"],
    )


def main(argv):
    parser = argparse.ArgumentParser()
    parser.add_argument("specs", nargs="*", help="label=path entries")
    parser.add_argument("--dir", default=None, help="measure every *.png in this directory")
    parser.add_argument("--out", default="build/e2d/color_stats.json")
    parser.add_argument("--md", default=None)
    args = parser.parse_args(argv)

    items = []
    seen = set()
    for spec in args.specs:
        if "=" not in spec:
            raise SystemExit("bad spec %r (need label=path)" % spec)
        label, path = spec.split("=", 1)
        items.append((label, path))
        seen.add(os.path.basename(path))
    if args.dir:
        for name in sorted(os.listdir(args.dir)):
            if not name.lower().endswith(".png") or name in seen:
                continue
            items.append((os.path.splitext(name)[0], os.path.join(args.dir, name)))
    if not items:
        raise SystemExit("nothing to measure")

    results = {}
    for label, path in items:
        if not os.path.exists(path):
            print("MISSING %s -> %s" % (label, path))
            continue
        results[label] = measure(path)
        r = results[label]
        print("E2D_STATS %-28s sky(rgb=%s hue=%.0f sat=%.2f lum=%.2f) "
              "ground(rgb=%s hue=%.0f sat=%.2f med=%.2f)"
              % (label, "/".join("%.0f" % v for v in r["sky"]["mean_rgb_255"]),
                 r["sky"]["hue_deg_satweighted"], r["sky"]["sat_mean"],
                 r["sky"]["luminance_p50"],
                 "/".join("%.0f" % v for v in r["ground"]["mean_rgb_255"]),
                 r["ground"]["hue_deg_satweighted"], r["ground"]["sat_mean"],
                 r["ground"]["luminance_p50"]))

    if args.out:
        os.makedirs(os.path.dirname(args.out), exist_ok=True) if os.path.dirname(args.out) else None
        with open(args.out, "w") as handle:
            json.dump(results, handle, indent=1)
        print("wrote " + args.out)
    if args.md:
        lines = ["| image | sky RGB | sky hue | sky sat | sky L50 | ground RGB | ground hue "
                 "| ground sat | ground L50 |",
                 "| --- | --- | --- | --- | --- | --- | --- | --- | --- |"]
        for label in results:
            lines.append(fmt_row(label, results[label]))
        with open(args.md, "w") as handle:
            handle.write("\n".join(lines) + "\n")
        print("wrote " + args.md)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
