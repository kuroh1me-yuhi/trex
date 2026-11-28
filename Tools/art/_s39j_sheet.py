# -*- coding: utf-8 -*-
"""Stitch lad_*.png into one labelled sheet for a quick top-down read.

    <bundled python> Tools/art/_s39j_sheet.py
"""
import os

from PIL import Image, ImageDraw

PARTS = r"E:\gameset\Art\TripoAssets\S39\parts"
NAMES = ["01_head", "02_neck", "03_shoulder", "04_chest",
         "05_waist", "06_hip", "07_thigh", "08_knee",
         "09_shin", "10_ankle", "11_foot", "12_hand_l"]
CELL = 420
COLS = 4
ROWS = (len(NAMES) + COLS - 1) // COLS

sheet = Image.new("RGB", (CELL * COLS, CELL * ROWS), (34, 34, 36))
dr = ImageDraw.Draw(sheet)
for i, n in enumerate(NAMES):
    p = os.path.join(PARTS, "lad_%s.png" % n)
    if not os.path.exists(p):
        continue
    im = Image.open(p).convert("RGB").resize((CELL, CELL), Image.LANCZOS)
    x, y = (i % COLS) * CELL, (i // COLS) * CELL
    sheet.paste(im, (x, y))
    dr.rectangle([x, y, x + CELL - 1, y + CELL - 1], outline=(90, 90, 96))
    dr.text((x + 8, y + 6), n, fill=(255, 235, 120))
out = os.path.join(PARTS, "lad_sheet.png")
sheet.save(out)
print("SHEET", out, sheet.size, os.path.getsize(out))
