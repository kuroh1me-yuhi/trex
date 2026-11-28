"""S39g Gate1 prep: measure A-pose silhouette rows from the three-view front/left PNGs.

Outputs per-row min/max x of the figure mask (background estimated from corners),
then derives a scale (px per metre) from head-top to sole, and key row heights.
Writes landmarks_measure.json next to landmarks.json for the later build step.
"""

import json
import os

from PIL import Image

MV = r"E:\gameset\Art\Refs\s39_mv"
OUT = r"E:\gameset\Art\TripoAssets\S39\final"


def mask_of(path):
    im = Image.open(path).convert("RGB")
    w, h = im.size
    px = im.load()
    corners = [px[2, 2], px[w - 3, 2], px[2, h - 3], px[w - 3, h - 3]]
    bg = tuple(sum(c[i] for c in corners) // 4 for i in range(3))
    m = [[False] * w for _ in range(h)]
    for y in range(h):
        for x in range(w):
            r, g, b = px[x, y]
            d = abs(r - bg[0]) + abs(g - bg[1]) + abs(b - bg[2])
            m[y][x] = d > 60
    return m, w, h, bg


def row_extent(m, w, h):
    rows = {}
    for y in range(h):
        xs = [x for x in range(w) if m[y][x]]
        if xs:
            rows[y] = (min(xs), max(xs))
    return rows


def main():
    m, w, h, bg = mask_of(os.path.join(MV, "front.png"))
    rows = row_extent(m, w, h)
    top = min(rows)
    bottom = max(rows)
    ppm = (bottom - top) / 1.70
    cx = (min(v[0] for v in rows.values()) + max(v[1] for v in rows.values())) / 2
    print("front bg=%s top=%d bottom=%d px_per_m=%.1f" % (bg, top, bottom, ppm))
    report = {"px_per_m": ppm, "top_px": top, "bottom_px": bottom, "rows": {}}
    for hm in (1.70, 1.60, 1.45, 1.38, 1.30, 1.20, 1.07, 1.00, 0.95, 0.85, 0.75, 0.62, 0.55, 0.50, 0.40, 0.25, 0.10, 0.05):
        y = int(round(bottom - hm * ppm))
        if y in rows:
            x0, x1 = rows[y]
            report["rows"]["%.2f" % hm] = {
                "py": y,
                "x_min_m": round((x0 - cx) / ppm, 3),
                "x_max_m": round((x1 - cx) / ppm, 3),
                "width_m": round((x1 - x0) / ppm, 3),
            }
    print(json.dumps(report["rows"], indent=1))
    with open(os.path.join(OUT, "landmarks_measure.json"), "w", encoding="utf-8") as fh:
        json.dump(report, fh, indent=2)


main()
