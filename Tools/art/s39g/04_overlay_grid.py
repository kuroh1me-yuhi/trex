"""S39g step 4: overlay a metre grid on the raw-pose renders.

Maps world metres to pixels using grid_meta.json (ortho, 900x1200, S = ortho scale).
front: px_x = 450 + (X-cx)*s, px_y = 600 - (Z-cz)*s   (screen right = +X)
side : px_x = 450 + (Y-cy)*s, px_y = 600 - (Z-cz)*s   (screen right = +Y)
"""

import json
import sys

from PIL import Image, ImageDraw, ImageFont

META = r"E:\gameset\Art\TripoAssets\S39\final\grid_meta.json"
meta = json.load(open(META, encoding="utf-8"))
S = meta["S"]
cx, cy, cz = meta["centre"]
s = 1200.0 / S
font = ImageFont.load_default()

for name, path in meta["views"].items():
    im = Image.open(path).convert("RGB")
    draw = ImageDraw.Draw(im, "RGBA")
    # horizontal grid lines every 0.1 m in Z
    for k in range(-6, 7):
        z = cz + k * 0.1
        py = 600 - (z - cz) * s
        draw.line([(0, py), (900, py)], fill=(255, 0, 0, 90) if k % 5 == 0 else (0, 120, 255, 60), width=1)
        draw.text((2, py + 1), "z%.1f" % (k * 0.1), fill=(200, 0, 0, 255), font=font)
    # vertical grid every 0.1 m in horizontal axis
    horiz_c = cx if name == "front" else cy
    for k in range(-6, 7):
        h = horiz_c + k * 0.1
        px = 450 + (h - horiz_c) * s
        draw.line([(px, 0), (px, 1200)], fill=(0, 160, 0, 90) if k % 5 == 0 else (0, 120, 255, 50), width=1)
        draw.text((px + 2, 2), "%.1f" % (k * 0.1), fill=(0, 110, 0, 255), font=font)
    out = path.replace(".png", "_grid.png")
    im.save(out)
    print("[S39G-04] wrote " + out, flush=True)
