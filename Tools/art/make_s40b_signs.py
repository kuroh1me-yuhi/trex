"""S40b / 电梯下行到地底 —— 指示牌与提示牌贴图生成。

用 Pillow + 系统中文字体真实渲染，产出三张自发光牌面源图（PNG），
随后由 Tools/art/make_s40b_materials.py 导入为 /Game/S40b/Textures/T_S40B_*。

  T_S40B_SignLobby   2048x192  大厅 +X 开口指示牌「深层处理区 →」  (4.2 x 0.40 m, 10.5:1)
  T_S40B_SignPrompt  1024x512  呼叫面板提示「按 E 呼叫电梯」      (0.40 x 0.20 m, 2:1)
  T_S40B_SignB1       512x256  电梯层显「B1」                     (0.60 x 0.30 m, 2:1)

字体：C:\\Windows\\Fonts\\msyhbd.ttc（微软雅黑 Bold）。只把字形渲染进贴图，
不打包、不嵌入字体文件（许可见报告「已知问题」一节）。

跑法（无头，不需要 UE）：
  <bundled-python> Tools/art/make_s40b_signs.py
"""

import os
import sys

from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
OUT_DIR = os.path.join(HERE, "sources", "s40b")

# 牌面语言：深底 + 冷白字 + 青色强调（与 S40a 的 emissive 青色一致）
BG = (6, 9, 12, 255)
WHITE = (232, 240, 246, 255)
CYAN = (26, 217, 255, 255)
CYAN_DIM = (18, 120, 148, 255)

FONT_BOLD_CANDIDATES = [
    r"C:\Windows\Fonts\msyhbd.ttc",
    r"C:\Windows\Fonts\msyh.ttc",
    r"C:\Windows\Fonts\simhei.ttf",
]


def pick_font_path():
    for candidate in FONT_BOLD_CANDIDATES:
        if os.path.isfile(candidate):
            return candidate
    raise RuntimeError("no CJK font found; looked at %s" % FONT_BOLD_CANDIDATES)


FONT_PATH = pick_font_path()


def font(size):
    return ImageFont.truetype(FONT_PATH, size)


def text_size(draw, text, fnt):
    box = draw.textbbox((0, 0), text, font=fnt)
    return box[2] - box[0], box[3] - box[1]


def glow_text(img, xy, text, fnt, color, glow_color, radius=10, strength=1.0, anchor="mm"):
    """先画一层模糊的辉光，再压清晰的字芯。"""
    layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
    ImageDraw.Draw(layer).text(xy, text, font=fnt, fill=glow_color, anchor=anchor)
    blurred = layer.filter(ImageFilter.GaussianBlur(radius))
    if strength < 1.0:
        alpha = blurred.getchannel("A").point(lambda a: int(a * strength))
        blurred.putalpha(alpha)
    img.alpha_composite(blurred)
    ImageDraw.Draw(img).text(xy, text, font=fnt, fill=color, anchor=anchor)


def draw_arrow(draw, box, color, glow=True, glow_color=CYAN):
    """画一个指向 +X 的实心箭头（不用字体里的 →，保证笔画权重可控）。"""
    x0, y0, x1, y1 = box
    h = y1 - y0
    tail_h = h * 0.30
    head_len = x1 - x0 - (x1 - x0) * 0.42
    cy = (y0 + y1) * 0.5
    poly = [
        (x0, cy - tail_h * 0.5),
        (x0 + head_len, cy - tail_h * 0.5),
        (x0 + head_len, y0),
        (x1, cy),
        (x0 + head_len, y1),
        (x0 + head_len, cy + tail_h * 0.5),
        (x0, cy + tail_h * 0.5),
    ]
    if glow:
        layer = Image.new("RGBA", draw._image.size, (0, 0, 0, 0))
        ImageDraw.Draw(layer).polygon(poly, fill=glow_color)
        draw._image.alpha_composite(layer.filter(ImageFilter.GaussianBlur(9)))
    draw.polygon(poly, fill=color)


def box_frame(draw, box, color, width=6, radius=18):
    draw.rounded_rectangle(box, radius=radius, outline=color, width=width)


def letterspace(draw, xy, text, fnt, color, spacing, anchor_left=True):
    """逐字排版，做出宽字距的工程标牌观感。"""
    widths = [text_size(draw, ch, fnt)[0] for ch in text]
    total = sum(widths) + spacing * (len(text) - 1)
    x, y = xy
    if not anchor_left:
        x -= total * 0.5
    for ch, w in zip(text, widths):
        draw.text((x, y), ch, font=fnt, fill=color, anchor="lm")
        x += w + spacing
    return total


def make_lobby_sign():
    """2048x192：深层处理区 →  （大厅 +X 开口上方）"""
    w, h = 2048, 192
    img = Image.new("RGBA", (w, h), BG)
    draw = ImageDraw.Draw(img)

    # 极淡的横向渐变，避免纯色平板发死
    for x in range(w):
        t = x / (w - 1.0)
        a = int(10 + 18 * t)
        draw.line([(x, 0), (x, h)], fill=(10, 40, 52, a))

    # 内框 + 顶部细高光
    draw.rectangle([0, 0, w - 1, h - 1], outline=(0, 0, 0, 0))
    draw.line([(0, 2), (w, 2)], fill=(40, 150, 180, 90), width=2)
    draw.line([(0, h - 3), (w, h - 3)], fill=(40, 150, 180, 55), width=2)

    main_font = font(118)
    label = "深层处理区"
    lw, lh = text_size(draw, label, main_font)

    arrow_w = 168
    gap = 56
    total = lw + gap + arrow_w
    x0 = (w - total) * 0.5

    glow_text(img, (x0, h * 0.5), label, main_font, WHITE, (90, 210, 235, 150), radius=12)

    draw = ImageDraw.Draw(img)
    ax0 = x0 + lw + gap
    draw_arrow(draw, (ax0, h * 0.5 - 46, ax0 + arrow_w, h * 0.5 + 46), CYAN)

    # 左侧青色定位块（工程牌惯例：读起来像"区域"标识）
    draw.rectangle([40, h * 0.5 - 40, 52, h * 0.5 + 40], fill=CYAN_DIM)
    return img


def make_prompt_sign():
    """1024x512：按 E 呼叫电梯（门旁呼叫面板）"""
    w, h = 1024, 512
    img = Image.new("RGBA", (w, h), BG)
    draw = ImageDraw.Draw(img)

    # 牌面：圆角方框 + 青色描边辉光
    glow = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    ImageDraw.Draw(glow).rounded_rectangle([16, 16, w - 16, h - 16], radius=34,
                                           outline=(26, 217, 255, 255), width=8)
    img.alpha_composite(glow.filter(ImageFilter.GaussianBlur(14)))
    draw = ImageDraw.Draw(img)
    box_frame(draw, [16, 16, w - 16, h - 16], (26, 190, 224, 255), width=5, radius=34)

    # 「按 E 呼叫电梯」：E 单独用青色，居中排版
    main_font = font(132)
    seg_a, seg_e, seg_b = "按 ", "E", " 呼叫电梯"
    wa = text_size(draw, seg_a, main_font)[0]
    we = text_size(draw, seg_e, main_font)[0]
    wb = text_size(draw, seg_b, main_font)[0]
    total = wa + we + wb
    x = (w - total) * 0.5
    cy = 214

    glow_text(img, (x, cy), seg_a, main_font, WHITE, (120, 220, 240, 130), radius=10, anchor="lm")
    x += wa
    draw = ImageDraw.Draw(img)
    # E 的青色圆角底
    pad_x, pad_y = 22, 20
    draw.rounded_rectangle([x - pad_x, cy - 74 - pad_y, x + we + pad_x, cy + 34 + pad_y],
                           radius=18, fill=(8, 58, 74, 255), outline=CYAN, width=4)
    glow_text(img, (x, cy), seg_e, main_font, CYAN, (26, 217, 255, 200), radius=16, anchor="lm")
    x += we
    glow_text(img, (x, cy), seg_b, main_font, WHITE, (120, 220, 240, 130), radius=10, anchor="lm")

    # 英文副行 + 一条青色分隔线
    draw = ImageDraw.Draw(img)
    draw.line([(300, 336), (w - 300, 336)], fill=(26, 150, 180, 160), width=3)
    sub_font = font(40)
    letterspace(draw, (w * 0.5, 398), "PRESS  E  TO  CALL", sub_font, (150, 210, 226, 235),
                spacing=6, anchor_left=False)
    return img


def make_floor_indicator():
    """512x256：B1（门上方的层显）"""
    w, h = 512, 256
    img = Image.new("RGBA", (w, h), BG)
    draw = ImageDraw.Draw(img)

    draw.rectangle([8, 8, w - 8, h - 8], outline=(26, 150, 180, 120), width=3)

    big = font(136)
    glow_text(img, (w * 0.5, 118), "B1", big, CYAN, (26, 217, 255, 190), radius=16)

    draw = ImageDraw.Draw(img)
    sub = font(26)
    letterspace(draw, (w * 0.5, 208), "DEEP PROCESSING", sub, (120, 190, 210, 210),
                spacing=4, anchor_left=False)
    return img


def main():
    if not os.path.isdir(OUT_DIR):
        os.makedirs(OUT_DIR)

    jobs = [
        ("T_S40B_SignLobby.png", make_lobby_sign),
        ("T_S40B_SignPrompt.png", make_prompt_sign),
        ("T_S40B_SignB1.png", make_floor_indicator),
    ]
    for name, builder in jobs:
        img = builder()
        # 素材以不透明 RGB 落盘：材质是 MSM_UNLIT，靠 Emissive 发光，黑底即不亮
        path = os.path.join(OUT_DIR, name)
        img.convert("RGB").save(path, "PNG", optimize=True)
        size = os.path.getsize(path)
        print("S40B_SIGN_OK %s %dx%d %d bytes" % (name, img.size[0], img.size[1], size))
        if size < 2000:
            raise RuntimeError("sign too small, something rendered empty: %s" % path)

    print("S40B_SIGNS_DONE dir=%s font=%s" % (OUT_DIR, FONT_PATH))
    return 0


if __name__ == "__main__":
    sys.exit(main())
