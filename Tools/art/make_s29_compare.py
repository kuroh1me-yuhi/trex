"""S29: composite the 4 A/B screenshot groups into side-by-side comparison PNGs.

Reads Saved/Screenshots/S29/S29_01_forest_s28.png + _s29.png (as requested by
world.s29shot) and writes game/阶段/assets/S29/S29_01_forest_compare.png etc.

Each panel keeps its native 1920x1080; a caption strip is drawn on top of each half so
the evidence image says which set it is (S28 realistic vs S29 high-poly).

Usage: python Tools/art/make_s29_compare.py [--src DIR] [--dst DIR]
"""
import argparse
import os
import sys

from PIL import Image, ImageDraw, ImageFont

PROJECT = r"E:\gameset"
GROUPS = [
    ("01", "forest", "Green forest"),
    ("02", "pine", "Pine forest"),
    ("03", "desert", "Desert"),
    ("04", "mountain", "Mountain"),
]
FONT_CANDIDATES = [
    r"C:\Windows\Fonts\segoeuib.ttf",
    r"C:\Windows\Fonts\arialbd.ttf",
    r"C:\Windows\Fonts\arial.ttf",
]


def load_font(size):
    for path in FONT_CANDIDATES:
        if os.path.exists(path):
            try:
                return ImageFont.truetype(path, size)
            except OSError:
                pass
    return ImageFont.load_default()


def caption(img, text, font):
    draw = ImageDraw.Draw(img, "RGBA")
    pad = 10
    box = draw.textbbox((0, 0), text, font=font)
    width = box[2] - box[0] + pad * 2
    height = box[3] - box[1] + pad * 2
    draw.rectangle([0, 0, width, height], fill=(0, 0, 0, 165))
    draw.text((pad, pad - box[1]), text, font=font, fill=(255, 235, 160, 255))
    return img


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--src", default=os.path.join(PROJECT, "Saved", "Screenshots", "S29"))
    parser.add_argument("--dst", default=os.path.join(PROJECT, "game", "阶段", "assets", "S29"))
    args = parser.parse_args()

    font = load_font(30)
    os.makedirs(args.dst, exist_ok=True)
    made = 0
    for number, name, label in GROUPS:
        before = os.path.join(args.src, "S29_%s_%s_s28.png" % (number, name))
        after = os.path.join(args.src, "S29_%s_%s_s29.png" % (number, name))
        if not (os.path.exists(before) and os.path.exists(after)):
            print("SKIP %s: missing %s / %s" % (name, os.path.basename(before), os.path.basename(after)))
            continue
        left = Image.open(before).convert("RGB")
        right = Image.open(after).convert("RGB")
        if left.size != right.size:
            right = right.resize(left.size)
        caption(left, "%s - S28 realistic (2 LOD, 2K)" % label, font)
        caption(right, "%s - S29 high-poly (4 LOD, 4K)" % label, font)
        compare = Image.new("RGB", (left.width * 2, left.height))
        compare.paste(left, (0, 0))
        compare.paste(right, (left.width, 0))
        out = os.path.join(args.dst, "S29_%s_%s_compare.png" % (number, name))
        compare.save(out)
        made += 1
        print("%-9s %dx%d -> %s" % (name, compare.width, compare.height, out))

        # 单张也一起归档（报告里要能点开 before/after）
        for tag, img in (("s28", Image.open(before).convert("RGB")),
                         ("s29", Image.open(after).convert("RGB"))):
            dst = os.path.join(args.dst, "S29_%s_%s_%s.png" % (number, name, tag))
            img.save(dst)
        print("%-9s archived before/after" % name)
    print("done: %d compare images -> %s" % (made, args.dst))
    return 0 if made == len(GROUPS) else 1


sys.exit(main())
