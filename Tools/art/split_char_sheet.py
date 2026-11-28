"""Split a 3-view character sheet (front / side / back) into squished 1:1 white-background views."""
import sys
from pathlib import Path

from PIL import Image

SRC = Path(r"E:\gameset\Art\Refs\s39_mv\sheet_src")
OUT = Path(r"E:\gameset\Art\Refs\s39_mv")
NAMES = ["front", "left", "back"]
PAD_RATIO = 0.06
SIZE = 1024
WHITE_THRESHOLD = 244


def column_occupancy(img: Image.Image):
    small = img.convert("RGB").resize((img.width, min(img.height, 512)))
    px = small.load()
    w, h = small.size
    cols = [0] * w
    for x in range(w):
        n = 0
        for y in range(h):
            r, g, b = px[x, y]
            if r < WHITE_THRESHOLD or g < WHITE_THRESHOLD or b < WHITE_THRESHOLD:
                n += 1
        cols[x] = n
    return cols


def clusters(cols, min_run=8, gap=12):
    runs = []
    start = None
    empty = 0
    for x, c in enumerate(cols):
        if c > 1:
            if start is None:
                start = x
            empty = 0
        else:
            if start is not None:
                empty += 1
                if empty >= gap:
                    runs.append((start, x - empty))
                    start = None
    if start is not None:
        runs.append((start, len(cols) - 1))
    return [(a, b) for a, b in runs if b - a >= min_run]


def bbox_of(img: Image.Image, x0: int, x1: int):
    crop = img.crop((max(0, x0 - 20), 0, min(img.width, x1 + 20), img.height)).convert("RGB")
    px = crop.load()
    w, h = crop.size
    minx, miny, maxx, maxy = w, h, -1, -1
    for y in range(h):
        for x in range(w):
            r, g, b = px[x, y]
            if r < WHITE_THRESHOLD or g < WHITE_THRESHOLD or b < WHITE_THRESHOLD:
                if x < minx:
                    minx = x
                if y < miny:
                    miny = y
                if x > maxx:
                    maxx = x
                if y > maxy:
                    maxy = y
    if maxx < 0:
        return None
    return (crop, minx, miny, maxx, maxy)


def main():
    img = Image.open(SRC).convert("RGB")
    cols = column_occupancy(img)
    runs = clusters(cols)
    print("RUNS", runs)
    if len(runs) != 3:
        print("ERROR: expected 3 figure clusters, got", len(runs))
        return 1
    for name, (x0, x1) in zip(NAMES, runs):
        found = bbox_of(img, x0, x1)
        if not found:
            print("ERROR: empty cluster", name)
            return 1
        crop, minx, miny, maxx, maxy = found
        bx0 = max(0, x0 - 20) + minx
        bx1 = max(0, x0 - 20) + maxx
        by0, by1 = miny, maxy
        fw, fh = bx1 - bx0, by1 - by0
        pad = int(max(fw, fh) * PAD_RATIO)
        side = max(fw, fh) + 2 * pad
        canvas = Image.new("RGB", (side, side), (255, 255, 255))
        piece = img.crop((bx0, by0, bx1, by1))
        canvas.paste(piece, ((side - fw) // 2, (side - fh) // 2))
        canvas = canvas.resize((SIZE, SIZE), Image.LANCZOS)
        out = OUT / f"{name}.png"
        canvas.save(out)
        print(f"{name}: src_box=({bx0},{by0},{bx1},{by1}) size={fw}x{fh} -> {out}")

    # right view = mirrored left view
    left = Image.open(OUT / "left.png")
    left.transpose(Image.FLIP_LEFT_RIGHT).save(OUT / "right.png")
    print("right: mirrored left")
    return 0


if __name__ == "__main__":
    sys.exit(main())
