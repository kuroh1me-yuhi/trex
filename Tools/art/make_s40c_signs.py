# -*- coding: utf-8 -*-
"""S40c 海底隧道走廊：真实牌面贴图生成（PIL）。

只把字形 + 箭头渲染成 PNG，贴到 UE 里由 M_S40B_Sign（SignTex / Brightness 参数）
的材质实例显示；不生成任何"纯色方块"当牌面。

产出（Tools/art/sources/s40c/）：
  T_S40C_SignEnd.png    走廊尽头「火箭大厅 →」（2048x256，8:1）
  T_S40C_SignEntry.png  走廊入口「深层处理区」（2048x256，8:1）
"""
import os
from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "sources", "s40c")

FONT_BOLD_CANDIDATES = [
    r"C:\Windows\Fonts\msyhbd.ttc",
    r"C:\Windows\Fonts\msyh.ttc",
    r"C:\Windows\Fonts\simhei.ttf",
]

BG = (6, 9, 12)
WHITE = (232, 240, 246)
CYAN = (26, 217, 255)
AMBER = (255, 176, 74)
DIM = (120, 168, 186)


def pick_font_path():
    for candidate in FONT_BOLD_CANDIDATES:
        if os.path.exists(candidate):
            return candidate
    raise RuntimeError("no CJK font found; looked at %s" % FONT_BOLD_CANDIDATES)


FONT_PATH = pick_font_path()


def font(size):
    return ImageFont.truetype(FONT_PATH, size)


def text_size(draw, text, fnt):
    box = draw.textbbox((0, 0), text, font=fnt)
    return box[2] - box[0], box[3] - box[1]


def glow_text(img, xy, text, fnt, color, glow_color, radius=10, anchor="lm"):
    layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
    ImageDraw.Draw(layer).text(xy, text, font=fnt, fill=glow_color, anchor=anchor)
    layer = layer.filter(ImageFilter.GaussianBlur(radius))
    img.alpha_composite(layer)
    img.alpha_composite(layer)
    ImageDraw.Draw(img).text(xy, text, font=fnt, fill=color, anchor=anchor)


def draw_arrow(draw, box, color, glow_color=CYAN):
    """实心箭头（指向 +X，贴在牌面右侧）。"""
    x0, y0, x1, y1 = box
    cy = (y0 + y1) * 0.5
    shaft_x1 = x0 + (x1 - x0) * 0.55
    draw.polygon([(x0, cy - (y1 - y0) * 0.16), (shaft_x1, cy - (y1 - y0) * 0.16),
                  (shaft_x1, y0), (x1, cy), (shaft_x1, y1),
                  (shaft_x1, cy + (y1 - y0) * 0.16), (x0, cy + (y1 - y0) * 0.16)],
                 fill=color)
    draw.line([(x0, cy), (shaft_x1, cy)], fill=color, width=6)


def box_frame(draw, box, color, width=5, radius=14):
    draw.rounded_rectangle(box, radius=radius, outline=color, width=width)


def scanlines(draw, w, h, step=3, alpha=26):
    for y in range(0, h, step):
        draw.line([(0, y), (w, y)], fill=(0, 0, 0, alpha), width=1)


def letterspace(draw, xy, text, fnt, color, spacing, anchor_left=True):
    x, y = xy
    for ch in text:
        draw.text((x, y), ch, font=fnt, fill=color, anchor="lm")
        x += text_size(draw, ch, fnt)[0] + spacing
    return x


def new_canvas(w, h):
    img = Image.new("RGBA", (w, h), BG + (255,))
    return img


def finish(img, path):
    draw = ImageDraw.Draw(img)
    scanlines(draw, img.size[0], img.size[1])
    # 内边框
    box_frame(draw, (6, 6, img.size[0] - 7, img.size[1] - 7), (28, 62, 74, 255), 3, 10)
    img.convert("RGB").save(path)
    print("WROTE %s (%dx%d)" % (path, img.size[0], img.size[1]))


def make_end_sign():
    w, h = 2048, 256
    img = new_canvas(w, h)
    draw = ImageDraw.Draw(img)
    # 左侧色条 + 区块号
    draw.rectangle([0, 0, 18, h], fill=CYAN + (255,))
    main_font = font(124)
    sub_font = font(34)
    letterspace(draw, (52, 52), "SECTOR 07", sub_font, (120, 200, 224, 255), 6)
    glow_text(img, (50, 138), "火箭大厅", main_font, WHITE, (110, 220, 245, 160), radius=14)
    draw = ImageDraw.Draw(img)
    label_w, _ = text_size(draw, "火箭大厅", main_font)
    ax0 = 50 + label_w + 56
    draw_arrow(draw, (ax0, 92, ax0 + 190, 200), CYAN)
    letterspace(draw, (ax0 + 214, 146), "ROCKET HALL", font(52), (170, 232, 250, 255), 8)
    # 右端距离提示
    tail = "120 m"
    tw, _ = text_size(draw, tail, font(46))
    glow_text(img, (w - 64 - tw, 148), tail, font(46), AMBER, (255, 150, 40, 140), radius=10)
    finish(img, os.path.join(OUT, "T_S40C_SignEnd.png"))


def make_entry_sign():
    w, h = 2048, 256
    img = new_canvas(w, h)
    draw = ImageDraw.Draw(img)
    draw.rectangle([0, 0, 18, h], fill=AMBER + (255,))
    letterspace(draw, (52, 52), "DEEP PROCESSING", font(34), (206, 168, 120, 255), 6)
    glow_text(img, (50, 138), "深层处理区", font(118), WHITE, (255, 200, 140, 150), radius=12)
    draw = ImageDraw.Draw(img)
    label_w, _ = text_size(draw, "深层处理区", font(118))
    ax0 = 50 + label_w + 56
    draw_arrow(draw, (ax0, 96, ax0 + 170, 196), AMBER, AMBER)
    letterspace(draw, (ax0 + 196, 146), "TRANSIT TUNNEL 07", font(40), (226, 208, 176, 255), 6)
    finish(img, os.path.join(OUT, "T_S40C_SignEntry.png"))


def main():
    if not os.path.isdir(OUT):
        os.makedirs(OUT)
    make_end_sign()
    make_entry_sign()
    print("S40C_SIGNS_OK dir=%s" % OUT)


main()
