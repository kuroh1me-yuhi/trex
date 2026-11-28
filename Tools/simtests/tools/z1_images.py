"""把 z1_profile 输出的 PPM 转 PNG，并拼 v14/v15 四联对比图。

用法：python z1_images.py
输入：build/z1/baseline_v14_{height,biomes}.ppm、build/z1/z1_v15_final_{height,biomes}.ppm
输出：build/z1/z1_height_v14.png、z1_biomes_v14.png、z1_height_v15.png、z1_biomes_v15.png、z1_compare.png
"""
import os
from PIL import Image, ImageDraw

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
Z1 = os.path.join(ROOT, "build", "z1")


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    # P6\n<w> <h>\n255\n
    fields = []
    pos = 2
    while len(fields) < 3:
        while pos < len(data) and data[pos:pos + 1].isspace():
            pos += 1
        if data[pos:pos + 1] == b"#":
            while data[pos:pos + 1] not in (b"\n", b""):
                pos += 1
            continue
        start = pos
        while pos < len(data) and not data[pos:pos + 1].isspace():
            pos += 1
        fields.append(int(data[start:pos]))
    pos += 1
    w, h, _ = fields
    return Image.frombytes("RGB", (w, h), data[pos:pos + w * h * 3])


def load(name):
    path = os.path.join(Z1, name)
    if not os.path.exists(path):
        raise SystemExit(f"missing: {path}")
    return read_ppm(path)


def label(img, text, size=760):
    out = img.resize((size, size), Image.NEAREST)
    d = ImageDraw.Draw(out)
    d.rectangle([0, 0, size, 26], fill=(0, 0, 0))
    d.text((8, 7), text, fill=(255, 255, 255))
    return out


def save(img, name):
    path = os.path.join(Z1, name)
    img.save(path)
    print("wrote", path, img.size)


def main():
    v14h = load("baseline_v14_height.ppm")
    v14b = load("baseline_v14_biomes.ppm")
    v15h = load("z1_v15_final_height.ppm")
    v15b = load("z1_v15_final_biomes.ppm")

    save(label(v14h, "v14 height (ocean 2.5%, max 142 m)"), "z1_height_v14.png")
    save(label(v14b, "v14 biomes"), "z1_biomes_v14.png")
    save(label(v15h, "v15 height (10km window: ocean 23.5%, max 300 m; center = spawn shelf)"), "z1_height_v15.png")
    save(label(v15b, "v15 biomes"), "z1_biomes_v15.png")

    sheet = Image.new("RGB", (2 * 760 + 12, 2 * 760 + 12), (24, 24, 24))
    tiles = [
        (label(v14h, "v14 height (ocean 2.5%, max 142 m)"), 0, 0),
        (label(v15h, "v15 height (10km window: ocean 23.5%, max 300 m; center = spawn shelf)"), 772, 0),
        (label(v14b, "v14 biomes"), 0, 772),
        (label(v15b, "v15 biomes (plains/forest/desert/volcano/alpine/lake)"), 772, 772),
    ]
    for tile, x, y in tiles:
        sheet.paste(tile, (x, y))
    save(sheet, "z1_compare.png")

    # 宽视图：40 km 普查窗口（seed 1）。10 km 窗口正压在出生地大陆架上，
    # 不能代表全图；面积统计口径用的是这张 40 km 普查。
    w15h = load("z1_survey40_height.ppm")
    w15b = load("z1_survey40_biomes.ppm")
    wide = Image.new("RGB", (2 * 760 + 12, 760), (24, 24, 24))
    wide.paste(label(w15h, "v15 height, 40 km survey (ocean 36.3%, max 300 m)"), (0, 0))
    wide.paste(label(w15b, "v15 biomes, 40 km survey"), (772, 0))
    save(wide, "z1_wide_v15.png")


if __name__ == "__main__":
    main()
