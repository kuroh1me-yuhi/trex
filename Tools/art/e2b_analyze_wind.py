"""E2b stage 0: wind A/B measurement over the CARDS' OWN projected bounding box.

The region comes from the renderer, not from eyeballing: every card logs its projected screen
bbox ([E2bCARD] ... screen=on(x0,y0)-(x1,y1)) and the wind pair is taken with an identical
camera ([E2bSHOT] cam wind_a / wind_a2 / wind_b must show the same eye/pitch/yaw).

  signal      wind_a  (MPC_Wind Strength 0)  vs  wind_b  (Strength 3)
  noise floor wind_a  vs  wind_a2 (Strength 0, same 0.9 s spacing)  -> must be ~0
  control     everything outside the dilated card bbox              -> must be ~0

  python Tools/art/e2b_analyze_wind.py [dir] [--log path]
"""
import json
import os
import re
import sys

import numpy as np
from PIL import Image

DIR = "build/e2b"
LOG = os.path.join(DIR, "shots4.log")
args = sys.argv[1:]
rest = []
i = 0
while i < len(args):
    if args[i] == "--log" and i + 1 < len(args):
        LOG = args[i + 1]
        i += 2
        continue
    rest.append(args[i])
    i += 1
if rest:
    DIR = rest[0]
OUT = os.path.join(DIR, "wind_stats.json")


def load(name):
    path = os.path.join(DIR, name + ".png")
    if not os.path.exists(path):
        return None
    return np.asarray(Image.open(path).convert("RGB")).astype(np.int16)


def parse_log():
    boxes, cams = [], {}
    if not os.path.exists(LOG):
        return boxes, cams
    card_re = re.compile(r"\[E2bCARD\].*screen=on\((-?[\d.]+),(-?[\d.]+)\)-\((-?[\d.]+),(-?[\d.]+)\)")
    cam_re = re.compile(r"\[E2bSHOT\] cam (\S+) eye=\((-?[\d.]+),(-?[\d.]+),(-?[\d.]+)\) "
                        r"pitch=(-?[\d.]+) yaw=(-?[\d.]+)")
    stage = None
    with open(LOG, "r", encoding="utf-8", errors="replace") as fh:
        for line in fh:
            m = cam_re.search(line)
            if m:
                stage = m.group(1)
                cams[stage] = [float(m.group(i)) for i in range(2, 7)]
            m = card_re.search(line)
            if m:
                boxes.append((stage, [float(m.group(i)) for i in range(1, 5)]))
    return boxes, cams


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


def diff(a, b, region):
    delta = np.abs(a - b).max(axis=2)
    changed = delta > 10
    n = int(region.sum())
    outside = ~region
    m = int(outside.sum())
    return {
        "region_px": n,
        "region_pct_of_frame": round(100.0 * n / changed.size, 3),
        "changed_px": int((changed & region).sum()),
        "changed_pct_in_region": round(100.0 * float((changed & region).sum()) / max(n, 1), 3),
        "mean_delta_in_region": round(float(delta[region].mean()), 3),
        "max_delta_in_region": int(delta[region].max()) if n else 0,
        "control_px": m,
        "changed_px_control": int((changed & outside).sum()),
        "changed_pct_control": round(100.0 * float((changed & outside).sum()) / max(m, 1), 4),
        "mean_delta_control": round(float(delta[outside].mean()), 3),
        "max_delta_control": int(delta[outside].max()) if m else 0,
        "changed_pct_whole_frame": round(100.0 * float(changed.sum()) / changed.size, 3),
    }


boxes, cams = parse_log()
result = {"dir": os.path.abspath(DIR), "log": os.path.abspath(LOG), "cameras": cams,
          "wind": {}}

A, A2, B = load("wind_a"), load("wind_a2"), load("wind_b")
if A is not None and B is not None:
    h, w = A.shape[:2]
    # union of every card bbox logged for the wind set (last 9 [E2bCARD] lines)
    group = [b for b in boxes if b[0] in (None, "card_closeup", "card_cluster")][-9:]
    region = np.zeros((h, w), dtype=bool)
    for _, (x0, y0, x1, y1) in group:
        x0i, y0i = max(0, int(round(x0))), max(0, int(round(y0)))
        x1i, y1i = min(w - 1, int(round(x1))), min(h - 1, int(round(y1)))
        if x1i > x0i and y1i > y0i:
            region[y0i:y1i + 1, x0i:x1i + 1] = True
    result["cards_used"] = len(group)
    result["bbox_union"] = [min(int(b[1][0]) for b in group), min(int(b[1][1]) for b in group),
                            max(int(b[1][2]) for b in group), max(int(b[1][3]) for b in group)]
    result["wind"]["region_dilate_px"] = 8
    grown = dilate(region, 8)
    result["wind"]["signal_wind0_vs_wind3"] = diff(A, B, grown)
    if A2 is not None:
        result["wind"]["noise_floor_wind0_vs_wind0"] = diff(A, A2, grown)
    # a same-size patch of backdrop immediately ABOVE the card band: no cards there
    y0 = int(result["bbox_union"][1])
    patch = np.zeros((h, w), dtype=bool)
    patch[max(0, y0 - 260):max(1, y0 - 30), :] = True
    result["wind"]["control_patch_above_cards"] = diff(A, B, patch)

with open(OUT, "w", encoding="utf-8") as fh:
    json.dump(result, fh, indent=1, ensure_ascii=False)
print(json.dumps(result, indent=1, ensure_ascii=False))
print("wrote", os.path.abspath(OUT))
