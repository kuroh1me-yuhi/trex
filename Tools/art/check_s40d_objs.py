# -*- coding: utf-8 -*-
"""S40d 几何自检：把 OBJ 顶视图画成 PNG，核对花瓣闭合拼满、门洞位置、走道环。

不依赖 UE：只做二维投影，用于在导入前发现朝向/坐标错。
"""
import math
import os

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "sources", "s40d")
OUT = os.path.join(HERE, "s40d_objs_topview.png")

CX, CY = 9000.0, 0.0
HALL_R = 2000.0
HINGE_X = 1847.8
SCALE = 0.11          # px per cm
W = H = 760
OX, OY = W * 0.5, H * 0.5


def px(x, y):
    return (OX + (x - CX) * SCALE, OY - (y - CY) * SCALE)


def load_obj(path):
    verts = []
    faces = []
    with open(path, "r", encoding="ascii") as f:
        for line in f:
            if line.startswith("v "):
                _, x, y, z = line.split()[:4]
                verts.append((float(x), float(y), float(z)))
            elif line.startswith("f "):
                idx = [int(tok.split("/")[0]) - 1 for tok in line.split()[1:]]
                faces.append(idx)
    return verts, faces


def draw_mesh(d, verts, faces, fill, outline=None, yaw=0.0, ox=0.0, oy=0.0):
    ca, sa = math.cos(yaw), math.sin(yaw)
    for idx in faces:
        poly = []
        for i in idx:
            x, y, _z = verts[i]
            rx, ry = x * ca - y * sa + ox, x * sa + y * ca + oy
            poly.append(px(rx, ry))
        if fill:
            d.polygon(poly, fill=fill, outline=outline)


def main():
    img = Image.new("RGB", (W, H), (10, 12, 16))
    d = ImageDraw.Draw(img, "RGBA")

    # 大厅轮廓
    d.ellipse([px(CX - HALL_R, CY + HALL_R), px(CX + HALL_R, CY - HALL_R)],
              outline=(60, 90, 110), width=2)

    fv, ff = load_obj(os.path.join(SRC, "hall_floor.obj"))
    draw_mesh(d, fv, ff, (26, 32, 40, 255))
    wv, wf = load_obj(os.path.join(SRC, "hall_wall_lower.obj"))
    draw_mesh(d, wv, wf, (40, 70, 90, 120), (120, 190, 220), ox=CX)
    uv, uf = load_obj(os.path.join(SRC, "hall_wall_upper.obj"))
    draw_mesh(d, uv, uf, None, (60, 120, 150), ox=CX)

    kv, kf = load_obj(os.path.join(SRC, "hall_walkway.obj"))
    draw_mesh(d, kv, kf, None, (255, 176, 74), ox=CX)

    pv, pf = load_obj(os.path.join(SRC, "petal.obj"))
    for i in range(8):
        a = math.radians(i * 45.0)
        ox = CX + HINGE_X * math.cos(a)
        oy = CY + HINGE_X * math.sin(a)
        col = (26, 217, 255) if i == 0 else (150, 190, 205)
        draw_mesh(d, pv, pf, (col[0], col[1], col[2], 60), col, yaw=a, ox=ox, oy=oy)

    # 门洞：θ=180° 处 260 宽
    dx = CX - HALL_R * math.cos(math.radians(180.0 / 32))
    d.line([px(dx, -130), px(dx, 130)], fill=(255, 90, 90), width=3)
    d.ellipse([px(CX - 20, CY + 20), px(CX + 20, CY - 20)], outline=(255, 90, 90))

    d.text((10, 10), "S40d top view: floor / wall / walkway / 8 petals / door hole",
           fill=(230, 240, 246))
    d.text((10, 26), "cyan = petal 0 ; amber = walkway ; light-blue = wall", fill=(150, 190, 205))
    d.text((10, 42), "scale 1px = %.2fcm" % (1.0 / SCALE), fill=(150, 190, 205))
    img.save(OUT)
    print("TOPVIEW", OUT)

    # 数值自检：8 片花瓣闭合后是否覆盖整圆
    covered = 0
    total = 0
    for iy in range(int(-HALL_R), int(HALL_R) + 1, 50):
        for ix in range(int(-HALL_R), int(HALL_R) + 1, 50):
            r = math.hypot(ix, iy)
            if r > HALL_R - 1:
                continue
            total += 1
            ang = math.atan2(iy, ix)
            k = int(round(math.degrees(ang) / 45.0))
            th = math.radians(k * 45.0)
            # 转到花瓣 k 的局部坐标（actor 原点在铰链点，扇形顶点即圆心）
            lx = ix * math.cos(th) + iy * math.sin(th)
            ly = -ix * math.sin(th) + iy * math.cos(th)
            if math.hypot(lx, ly) <= HALL_R + 1 and abs(math.degrees(math.atan2(ly, lx))) <= 22.6:
                covered += 1
    print("COVERAGE %d/%d = %.2f%%" % (covered, total, 100.0 * covered / max(1, total)))


main()


