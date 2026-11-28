"""E2b stage 0: measure the gate screenshots.

Reads build/e2b/*.png (1920x1080) and prints, per image, the card silhouette statistics;
then the wind A/B frame differences.

The measurement contract (same as the one that worked in E2a v3, tightened):
  * card mask   = pixels whose colour is foliage (green over blue) in frame A, grown by a
                  margin so motion cannot leak outside it;
  * signal      = frame pair (wind_a, wind_b)            wind 0 -> 3
  * noise floor = frame pair (wind_a, wind_a2)           wind 0 -> 0, same 0.9 s spacing
  * control     = everything outside the grown card mask  (backdrop + sky: no grass)
A real WPO result needs signal >> noise floor inside the mask and control ~ 0.

  python Tools/art/e2b_analyze_shots.py [dir]
"""
import glob
import json
import os
import sys

import numpy as np
from PIL import Image

DIR = sys.argv[1] if len(sys.argv) > 1 else os.path.join("build", "e2b")
OUT = os.path.join(DIR, "shot_stats.json")
RESULT = {"dir": os.path.abspath(DIR), "images": {}, "wind": {}, "card": {}}


def load(name):
    path = os.path.join(DIR, name + ".png")
    if not os.path.exists(path):
        return None
    return np.asarray(Image.open(path).convert("RGB")).astype(np.int16)


def stats(img):
    if img is None:
        return None
    luma = img.mean(axis=2)
    return {"size": [int(img.shape[1]), int(img.shape[0])],
            "mean_luma": round(float(luma.mean()), 2),
            "min": int(img.min()), "max": int(img.max())}


def foliage_mask(img):
    r = img[:, :, 0].astype(np.int16)
    g = img[:, :, 1].astype(np.int16)
    b = img[:, :, 2].astype(np.int16)
    luma = (r + g + b) / 3.0
    # green over blue, and not blown out like the sky
    return ((g - b) > 5) & (luma < 235)


def dilate(mask, px):
    out = mask.copy()
    for _ in range(px):
        shifted = np.zeros_like(out)
        shifted[:-1, :] |= out[1:, :]
        shifted[1:, :] |= out[:-1, :]
        shifted[:, :-1] |= out[:, 1:]
        shifted[:, 1:] |= out[:, :-1]
        out |= shifted
    return out


def diff_stats(a, b, region):
    if a is None or b is None:
        return None
    if a.shape != b.shape:
        return {"error": "size mismatch %s vs %s" % (a.shape, b.shape)}
    delta = np.abs(a - b).max(axis=2)
    changed = delta > 10
    n = int(region.sum())
    res = {
        "region_px": n,
        "region_pct_of_frame": round(100.0 * n / changed.size, 3),
        "changed_px": int((changed & region).sum()),
        "changed_pct_in_region": round(100.0 * float((changed & region).sum()) / max(n, 1), 4),
        "mean_delta_in_region": round(float(delta[region].mean()), 3),
        "max_delta_in_region": int(delta[region].max()) if n else 0,
    }
    outside = ~region
    m = int(outside.sum())
    res["control_px"] = m
    res["changed_px_control"] = int((changed & outside).sum())
    res["changed_pct_control"] = round(100.0 * float((changed & outside).sum()) / max(m, 1), 4)
    res["mean_delta_control"] = round(float(delta[outside].mean()), 3)
    res["max_delta_control"] = int(delta[outside].max()) if m else 0
    return res


for name in ("atlas_raw", "card_single", "card_closeup", "card_cluster", "wind_a", "wind_a2",
             "wind_b"):
    img = load(name)
    RESULT["images"][name] = stats(img)
    if img is not None:
        mask = foliage_mask(img)
        if mask.any():
            ys, xs = np.nonzero(mask)
            RESULT["card"][name] = {
                "foliage_px": int(mask.sum()),
                "foliage_pct": round(100.0 * float(mask.sum()) / mask.size, 4),
                "bbox": [int(xs.min()), int(ys.min()), int(xs.max()), int(ys.max())],
            }
        else:
            RESULT["card"][name] = {"foliage_px": 0, "foliage_pct": 0.0}

A = load("wind_a")
A2 = load("wind_a2")
B = load("wind_b")
if A is not None:
    mask = dilate(foliage_mask(A), 10)
    ys, xs = np.nonzero(mask)
    RESULT["wind"]["mask"] = {
        "pixels": int(mask.sum()),
        "pct_of_frame": round(100.0 * float(mask.sum()) / mask.size, 3),
        "bbox": [int(xs.min()), int(ys.min()), int(xs.max()), int(ys.max())] if mask.any() else None,
        "margin_px": 10,
    }
    RESULT["wind"]["noise_floor_wind0_vs_wind0"] = diff_stats(A, A2, mask)
    RESULT["wind"]["signal_wind0_vs_wind3"] = diff_stats(A, B, mask)

with open(OUT, "w", encoding="utf-8") as fh:
    json.dump(RESULT, fh, indent=1, ensure_ascii=False)

print(json.dumps(RESULT, indent=1, ensure_ascii=False))
print("wrote", os.path.abspath(OUT))
