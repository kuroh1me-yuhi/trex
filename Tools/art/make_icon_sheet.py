"""world - S7.5 icon contact sheet (Pillow, no Blender needed).

Builds one PNG grid from Art/Icons/*.png so the whole 100-icon set can be reviewed
(and screenshotted) at a glance. Not an engine asset: output goes to build/art/.

Usage:
  python Tools/art/make_icon_sheet.py --icons Art/Icons --manifest Art/icons.json --out build/art/icons_sheet.png
"""

import argparse
import json
import os

from PIL import Image, ImageDraw, ImageFont

BACKGROUND = (24, 27, 31)
CELL_BG = (32, 36, 41)
TEXT = (196, 208, 216)
ACCENT = (5, 217, 255)


def load_font(size):
    for candidate in ("C:/Windows/Fonts/consola.ttf", "C:/Windows/Fonts/segoeui.ttf"):
        if os.path.exists(candidate):
            try:
                return ImageFont.truetype(candidate, size)
            except OSError:
                pass
    try:
        return ImageFont.load_default(size=size)
    except TypeError:
        return ImageFont.load_default()


def short_name(name):
    text = name.replace("T_Icon_Machine_", "").replace("T_Icon_", "")
    return text[:22]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--icons", default="Art/Icons")
    parser.add_argument("--manifest", default="Art/icons.json")
    parser.add_argument("--out", default="build/art/icons_sheet.png")
    parser.add_argument("--cell", type=int, default=128)
    parser.add_argument("--cols", type=int, default=10)
    parser.add_argument("--title", default="world S7.5 - 100 icons (256px source, items + machines)")
    args = parser.parse_args()

    with open(args.manifest, "r", encoding="utf-8") as handle:
        manifest = json.load(handle)
    icons = manifest["icons"]

    cell = args.cell
    pad = 4
    label_height = 14
    title_height = 30
    cols = args.cols
    rows = (len(icons) + cols - 1) // cols
    width = cols * (cell + pad) + pad
    height = title_height + rows * (cell + label_height + pad) + pad
    sheet = Image.new("RGB", (width, height), BACKGROUND)
    draw = ImageDraw.Draw(sheet)
    title_font = load_font(15)
    label_font = load_font(9)
    draw.text((pad + 2, 7), args.title, font=title_font, fill=ACCENT)

    for index, entry in enumerate(icons):
        row, col = divmod(index, cols)
        x = pad + col * (cell + pad)
        y = title_height + pad + row * (cell + label_height + pad)
        draw.rectangle([x, y, x + cell, y + cell], fill=CELL_BG)
        path = os.path.join(args.icons, entry["name"] + ".png")
        if os.path.exists(path):
            icon = Image.open(path).convert("RGBA").resize((cell, cell), Image.LANCZOS)
            sheet.paste(icon, (x, y), icon)
        else:
            draw.text((x + 6, y + cell // 2), "MISSING", font=label_font, fill=(220, 60, 60))
        label = short_name(entry["name"])
        draw.text((x + 2, y + cell + 2), label, font=label_font, fill=TEXT)

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    sheet.save(args.out)
    print("SHEET_OK %s %dx%d icons=%d" % (args.out, width, height, len(icons)))


main()
