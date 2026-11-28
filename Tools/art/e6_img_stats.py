"""E6 image statistics: ground-region colour / saturation / luminance + gray-vs-warm split.

Usage:
  python Tools/art/e6_img_stats.py build/e6/e6_desert_before.png [more.png ...]

For every image it reports the same region (the lower ground band, y = 45 %..98 % of the
frame) in sRGB and linear:
  mean RGB, mean HSV saturation, Rec.709 luminance,
  gray fraction (sat < 0.10) and warm-earth fraction (15 deg <= hue <= 55 deg, sat > 0.12).
The moss / slope panels use the full frame minus the top 12 %.
"""
import json
import os
import sys

import numpy as np
from PIL import Image


def load(path):
    image = Image.open(path).convert("RGB")
    return np.asarray(image).astype(np.float32) / 255.0


def stats(rgb, mask):
    pixels = rgb[mask]
    if pixels.size == 0:
        return {}
    lin = np.power(pixels, 2.2)
    mx = pixels.max(axis=1)
    mn = pixels.min(axis=1)
    sat = np.where(mx > 1e-4, (mx - mn) / np.maximum(mx, 1e-4), 0.0)
    lum = pixels @ np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)
    r, g, b = pixels[:, 0], pixels[:, 1], pixels[:, 2]
    delta = np.maximum(mx - mn, 1e-6)
    hue = np.zeros_like(mx)
    idx = (mx == r)
    hue[idx] = ((g[idx] - b[idx]) / delta[idx]) % 6.0
    idx = (mx == g) & (mx != r)
    hue[idx] = (b[idx] - r[idx]) / delta[idx] + 2.0
    idx = (mx == b) & (mx != r) & (mx != g)
    hue[idx] = (r[idx] - g[idx]) / delta[idx] + 4.0
    hue *= 60.0
    warm = (hue >= 15.0) & (hue <= 58.0) & (sat > 0.12) & (lum > 0.10)
    gray = (sat < 0.10) & (lum > 0.10) & (lum < 0.80)
    green = (hue >= 70.0) & (hue <= 170.0) & (sat > 0.12) & (lum > 0.10)
    # hue spread: how many competing hues a pixel region has (the "confetti" planar smear
    # throws green/yellow/violet speckles into otherwise warm ground)
    warm_r = float(((hue >= 0.0) & (hue < 30.0)).mean())
    return {
        "pixels": int(pixels.shape[0]),
        "srgb_mean": [round(float(x), 4) for x in pixels.mean(axis=0)],
        "srgb_mean_255": [int(round(float(x) * 255)) for x in pixels.mean(axis=0)],
        "linear_mean": [round(float(x), 4) for x in lin.mean(axis=0)],
        "saturation_mean": round(float(sat.mean()), 4),
        "luminance_mean": round(float(lum.mean()), 4),
        "gray_fraction": round(float(gray.mean()), 4),
        "warm_earth_fraction": round(float(warm.mean()), 4),
        "warm_to_gray": round(float(warm.sum() / max(gray.sum(), 1)), 3),
        "green_fraction": round(float(green.mean()), 4),
        "hue_std_deg": round(float(np.minimum(hue, 360.0 - hue).std()), 2),
    }


def main(paths):
    out = {}
    for path in paths:
        rgb = load(path)
        h, w, _ = rgb.shape
        name = os.path.basename(path)
        region = np.zeros((h, w), dtype=bool)
        if "desert" in name:
            region[int(h * 0.45):int(h * 0.98), int(w * 0.05):int(w * 0.95)] = True
        else:
            region[int(h * 0.12):int(h * 0.98), :] = True
        entry = {"path": path, "region": "ground band 45-98 %" if "desert" in name else "frame 12-100 %"}
        entry.update(stats(rgb, region))
        out[name] = entry
        print("%-26s meanRGB=%s sat=%.3f lum=%.3f gray=%.3f warm=%.3f green=%.3f hueSD=%.1f"
              % (name, entry["srgb_mean_255"], entry["saturation_mean"],
                 entry["luminance_mean"], entry["gray_fraction"],
                 entry["warm_earth_fraction"], entry["green_fraction"],
                 entry["hue_std_deg"]))
    with open("build/e6/img_stats.json", "w", encoding="utf-8") as handle:
        json.dump(out, handle, indent=1, ensure_ascii=False)
    print("-> build/e6/img_stats.json")


if __name__ == "__main__":
    main(sys.argv[1:])
