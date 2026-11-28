# -*- coding: utf-8 -*-
"""把 lad_*.png 拼成一张带标签的 lad_sheet.png（4 列 3 行）。

    python Tools/art/s39_sheet.py

用宿主 python（PIL 在宿主运行时里，不在 Blender 的 python 里）。
"""

import os

from PIL import Image, ImageDraw

PARTS = r"E:\gameset\Art\TripoAssets\S39\parts"
NAMES = [
    "01_head", "02_neck", "03_shoulder", "04_chest",
    "05_waist", "06_hip", "07_thigh", "08_knee",
    "09_shin", "10_ankle", "11_foot", "12_hand_l",
]
COLS = 4
GAP = 4


def main():
    ims = []
    for n in NAMES:
        p = os.path.join(PARTS, "lad_%s.png" % n)
        if not os.path.exists(p):
            print("MISS", p)
            continue
        ims.append((n, Image.open(p).convert("RGB")))
    if not ims:
        print("NOTHING")
        return
    w, h = ims[0][1].size
    rows = (len(ims) + COLS - 1) // COLS
    sheet = Image.new("RGB", (w * COLS + GAP * (COLS - 1), h * rows + GAP * (rows - 1)), (22, 24, 28))
    draw = ImageDraw.Draw(sheet)
    for i, (name, im) in enumerate(ims):
        x = (i % COLS) * (w + GAP)
        y = (i // COLS) * (h + GAP)
        sheet.paste(im, (x, y))
        draw.text((x + 8, y + 6), name, fill=(255, 235, 90))
    out = os.path.join(PARTS, "lad_sheet.png")
    sheet.save(out)
    print("SHEET", out, sheet.size, "tiles", len(ims))


main()
