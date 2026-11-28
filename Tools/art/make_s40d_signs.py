# -*- coding: utf-8 -*-
"""S40d 火箭大厅：牌面/倒计时钟贴图生成（PIL）。

只渲染「字形 + 边框 + 扫描线」，贴到 UE 里由 M_S40B_Sign 材质实例
（SignTex / Brightness 参数）显示；不用纯色方块冒充牌面。

产出（Tools/art/sources/s40d/）：
  T_S40D_Countdown_10m.png  2048x512  青色  T-00:10:00  大厅待命
  T_S40D_Countdown_10s.png  2048x512  琥珀  T-00:00:10  倒计时进入终段
  T_S40D_Prompt.png         1024x256  青色  「按 E 启动发射程序」
  T_S40D_Bay.png            2048x256  青色  「火箭发射大厅 / LAUNCH BAY 39D」
"""
import os

from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "sources", "s40d")

FONT_BOLD_CANDIDATES = [
    r"C:\Windows\Fonts\msyhbd.ttc",
    r"C:\Windows\Fonts\msyh.ttc",
    r"C:\Windows\Fonts\simhei.ttf",
]
FONT_MONO_CANDIDATES = [
    r"C:\Windows\Fonts\consolab.ttf",
    r"C:\Windows\Fonts\consola.ttf",
    r"C:\Windows\Fonts\lucon.ttf",
]

BG = (6, 9, 12)
PANEL = (12, 18, 24)
WHITE = (232, 240, 246)
CYAN = (26, 217, 255)
AMBER = (255, 176, 74)
RED = (255, 92, 84)
DIM = (120, 168, 186)


def pick(candidates):
    for path in candidates:
        if os.path.exists(path):
            return path
    raise RuntimeError("no font found; looked at %s" % candidates)


FONT_CJK = pick(FONT_BOLD_CANDIDATES)
FONT_MONO = pick(FONT_MONO_CANDIDATES)


def font(size, mono=False):
    return ImageFont.truetype(FONT_MONO if mono else FONT_CJK, size)


def glow_text(img, xy, text, fnt, color, glow_color, radius=10, anchor="lm"):
    layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
    ImageDraw.Draw(layer).text(xy, text, font=fnt, fill=glow_color, anchor=anchor)
    layer = layer.filter(ImageFilter.GaussianBlur(radius))
    img.alpha_composite(layer)
    img.alpha_composite(layer)
    ImageDraw.Draw(img).text(xy, text, font=fnt, fill=color, anchor=anchor)


def scanlines(draw, w, h, step=3, alpha=26):
    for y in range(0, h, step):
        draw.line([(0, y), (w, y)], fill=(0, 0, 0, alpha), width=1)


def corner_ticks(draw, w, h, color, length=46, width=4, inset=12):
    pts = ((inset, inset, 1, 1), (w - inset, inset, -1, 1),
           (inset, h - inset, 1, -1), (w - inset, h - inset, -1, -1))
    for x, y, sx, sy in pts:
        draw.line([(x, y), (x + sx * length, y)], fill=color, width=width)
        draw.line([(x, y), (x, y + sy * length)], fill=color, width=width)


def new_canvas(w, h, bg=BG):
    return Image.new("RGBA", (w, h), bg + (255,))


def countdown(path, digits, label, accent, footer):
    w, h = 2048, 512
    img = new_canvas(w, h)
    d = ImageDraw.Draw(img, "RGBA")
    # 底板分区
    d.rectangle([0, 0, w, 96], fill=PANEL + (255,))
    d.rectangle([0, h - 72, w, h], fill=PANEL + (255,))
    d.line([(0, 96), (w, 96)], fill=accent + (140,), width=3)
    d.line([(0, h - 72), (w, h - 72)], fill=accent + (90,), width=3)
    corner_ticks(d, w, h, accent + (190,))
    # 顶部标签
    glow_text(img, (52, 50), label, font(46), WHITE, accent, 8)
    glow_text(img, (w - 52, 50), "LAUNCH CONTROL  /  BAY 39D", font(32), DIM, DIM, 5, "rm")
    # 主数字
    digits_font = font(272, mono=True)
    glow_text(img, (w * 0.5, 268), digits, digits_font, accent, accent, 22, "mm")
    # 底部注脚
    glow_text(img, (52, h - 36), footer, font(28), DIM, DIM, 4)
    glow_text(img, (w - 52, h - 36), "S40D  /  ROCKET HALL", font(28), DIM, DIM, 4, "rm")
    scanlines(d, w, h)
    img.convert("RGB").save(path)
    return path


def prompt(path):
    w, h = 1024, 256
    img = new_canvas(w, h)
    d = ImageDraw.Draw(img, "RGBA")
    d.rounded_rectangle([6, 6, w - 7, h - 7], radius=22, outline=CYAN + (200,), width=4)
    # 键帽
    d.rounded_rectangle([46, 62, 176, 196], radius=16, outline=WHITE + (230,), width=6)
    glow_text(img, (111, 129), "E", font(96), WHITE, CYAN, 12, "mm")
    glow_text(img, (216, 118), "按 E 启动发射程序", font(58), WHITE, CYAN, 10)
    glow_text(img, (218, 196), "PRESS E TO BEGIN LAUNCH SEQUENCE", font(26), DIM, DIM, 4)
    scanlines(d, w, h)
    img.convert("RGB").save(path)
    return path


def bay(path):
    w, h = 2048, 256
    img = new_canvas(w, h)
    d = ImageDraw.Draw(img, "RGBA")
    d.rectangle([0, 0, 26, h], fill=CYAN + (210,))
    glow_text(img, (74, 128), "火箭发射大厅", font(104), WHITE, CYAN, 14)
    glow_text(img, (78, 208), "ROCKET HALL  /  LAUNCH BAY 39D  /  CREW ACCESS", font(28), DIM, DIM, 4)
    glow_text(img, (w - 60, 128), "S40D", font(72, mono=True), CYAN, CYAN, 10, "rm")
    scanlines(d, w, h)
    img.convert("RGB").save(path)
    return path


def main():
    if not os.path.isdir(OUT):
        os.makedirs(OUT)
    jobs = [
        countdown(os.path.join(OUT, "T_S40D_Countdown_10m.png"), "T-00:10:00",
                  "MISSION CLOCK  /  HOLD", CYAN, "TEN MINUTES TO TERMINAL COUNT"),
        countdown(os.path.join(OUT, "T_S40D_Countdown_10s.png"), "T-00:00:10",
                  "TERMINAL COUNT  /  IGNITION", AMBER, "TEN SECONDS  /  ALL STATIONS READY"),
        prompt(os.path.join(OUT, "T_S40D_Prompt.png")),
        bay(os.path.join(OUT, "T_S40D_Bay.png")),
    ]
    for path in jobs:
        print("PNG %s (%d bytes)" % (path, os.path.getsize(path)))


main()
