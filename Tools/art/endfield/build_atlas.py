# -*- coding: utf-8 -*-
"""S41b: 终末地风格机器共享材质图集（4096×2048，8 个 1024² 单元）。

每个单元来自一套 CC0 2K 材质（ambientCG），降采样到 1024 后做风格化着色：
  body    PaintedMetal016  陶瓷白/银灰（主体）
  frame   Metal032         工业深灰（框架/结构）
  pipe    Metal064         管线金属
  grille  CorrugatedSteel009 通风格栅
  plinth  Concrete042C     底座
  signal  PaintedMetal016 × 柠檬黄 #F2D21B（信号色，只用于信号条）
  hazard  PaintedMetal016 黄黑斜纹警示（纹理，不是纯色）
  screen  SolarPanel003    屏幕底板（emission 单元为青色发光）

输出（JPEG/PNG，Blender 再把它们接入单材质 Principled BSDF）：
  atlas_basecolor.jpg / atlas_normal.jpg / atlas_orm.jpg (G=粗糙度 B=金属) / atlas_emission.jpg
用法（bundled python）：python build_atlas.py
"""
import glob
import os
import sys

import numpy as np
from PIL import Image

RES = r"E:\ResourceLibrary\materials"
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "_cache", "atlas")
CELL = 1024
ATLAS_W, ATLAS_H = 4 * CELL, 2 * CELL

# UV 单元位置：(列, 行)，行 0 = UV 底部（v 0–0.5），行 1 = 顶部
CELLS = {
    "body": (0, 1), "frame": (1, 1), "pipe": (2, 1), "grille": (3, 1),
    "plinth": (0, 0), "signal": (1, 0), "hazard": (2, 0), "screen": (3, 0),
}

SRC = {
    "PaintedMetal016": "acg_PaintedMetal016_2K",
    "Metal032": "acg_Metal032_2K",
    "Metal064": "acg_Metal064_2K",
    "CorrugatedSteel009": "acg_CorrugatedSteel009_2K",
    "Concrete042C": "acg_Concrete042C_2K",
    "Concrete034": "acg_Concrete034_2K",
    "SolarPanel003": "acg_SolarPanel003_2K",
}

YELLOW = np.array([0.949, 0.824, 0.106])  # #F2D21B 柠檬黄


def find_map(folder, suffix):
    hits = glob.glob(os.path.join(RES, folder, "*" + suffix))
    if not hits:
        raise SystemExit("missing map %s in %s" % (suffix, folder))
    return hits[0]


def load(folder, suffix):
    im = Image.open(find_map(folder, suffix)).convert("RGB")
    im = im.resize((CELL, CELL), Image.LANCZOS)
    return np.asarray(im).astype(np.float32) / 255.0


def load_set(mat):
    folder = SRC[mat]
    if glob.glob(os.path.join(RES, folder, "*_Metalness.jpg")):
        metal = load(folder, "_Metalness.jpg")
    else:  # 部分包（如 Concrete034）没有金属度图，按非金属处理
        metal = np.zeros((CELL, CELL, 3), np.float32)
    return {
        "color": load(folder, "_Color.jpg"),
        "normal": load(folder, "_NormalGL.jpg"),
        "rough": load(folder, "_Roughness.jpg"),
        "metal": metal,
    }


def lum(rgb):
    return (0.2126 * rgb[..., 0] + 0.7152 * rgb[..., 1] + 0.0722 * rgb[..., 2])[..., None]


def tint(arr, mult):
    return np.clip(arr * np.array(mult, dtype=np.float32), 0, 1)


def mono(arr_rgb):
    return np.repeat(arr_rgb[..., :1], 3, axis=2)


def main():
    os.makedirs(OUT, exist_ok=True)
    base = np.zeros((ATLAS_H, ATLAS_W, 3), np.float32)
    nrm = np.zeros((ATLAS_H, ATLAS_W, 3), np.float32)
    orm = np.zeros((ATLAS_H, ATLAS_W, 3), np.float32)
    emi = np.zeros((ATLAS_H, ATLAS_W, 3), np.float32)

    sets = {m: load_set(m) for m in SRC}

    # 每个单元的 (basecolor, normal, rough, metal, emission)
    cells = {}
    pm = sets["PaintedMetal016"]
    m032 = sets["Metal032"]
    m064 = sets["Metal064"]
    cor = sets["CorrugatedSteel009"]
    con = sets["Concrete042C"]
    sol = sets["SolarPanel003"]

    # 注意：PaintedMetal016 的 Color 本身是黄黑斜纹警示涂装，不能作为主体白漆。
    # 主体改用 Concrete034（浅灰哑光，近似陶瓷白/银灰），见报告「材质偏差」。
    cc = sets["Concrete034"]
    cells["body"] = (tint(cc["color"], (0.86, 0.88, 0.91)), cc["normal"], cc["rough"], np.zeros_like(cc["metal"]), None)
    cells["frame"] = (tint(m032["color"], (0.42, 0.44, 0.46)), m032["normal"], m032["rough"], m032["metal"] * 0.0 + 0.9, None)
    cells["pipe"] = (tint(m064["color"], (0.58, 0.62, 0.66)), m064["normal"], m064["rough"], np.ones_like(m064["metal"]) * 0.9, None)
    cells["grille"] = (tint(cor["color"], (0.62, 0.64, 0.66)), cor["normal"], cor["rough"], np.ones_like(cor["metal"]) * 0.8, None)
    cells["plinth"] = (tint(con["color"], (0.78, 0.78, 0.76)), con["normal"], con["rough"], np.zeros_like(con["metal"]), None)
    # 信号黄：纯黄涂层（亮度变化取自 PaintedMetal016 的涂装纹理，不是纯色）
    l = lum(pm["color"])
    ln = (l - l.min()) / max(1e-4, (l.max() - l.min()))
    sig_base = YELLOW[None, None, :] * (0.72 + 0.28 * ln)
    cells["signal"] = (np.clip(sig_base, 0, 1).astype(np.float32), pm["normal"], pm["rough"], pm["metal"] * 0.0, None)

    # 黄黑斜纹警示：直接用 PaintedMetal016 原始涂装（本身即黄黑斜纹）
    cells["hazard"] = (pm["color"], pm["normal"], pm["rough"], pm["metal"] * 0.0, None)

    # 屏幕：SolarPanel003 深色底 + 青色发光层
    scr_base = tint(sol["color"], (0.55, 0.62, 0.70))
    glow_src = lum(sol["color"])
    emi_cell = np.clip(np.array([0.20, 0.90, 1.00], np.float32) * (0.35 + 0.65 * glow_src), 0, 1)
    cells["screen"] = (scr_base, sol["normal"], sol["rough"], sol["metal"] * 0.0, emi_cell)

    for name, (c, r) in CELLS.items():
        bc, nm, ro, me, em = cells[name]
        px = c * CELL
        # PIL 行 0 在顶部（对应 UV v=1）：UV 行 r=1 → 上半部（py=0），r=0 → 下半部（py=CELL）
        py = (1 - r) * CELL
        ys = slice(py, py + CELL)
        xs = slice(px, px + CELL)
        base[ys, xs] = bc
        nrm[ys, xs] = nm
        orm[ys, xs, 0] = 1.0
        orm[ys, xs, 1] = ro[..., 0]
        orm[ys, xs, 2] = me[..., 0]
        if em is not None:
            emi[ys, xs] = em

    def save(arr, fname, q=90):
        im = Image.fromarray(np.clip(arr * 255 + 0.5, 0, 255).astype(np.uint8), "RGB")
        path = os.path.join(OUT, fname)
        im.save(path, quality=q, subsampling=0 if q >= 90 else 2)
        print(fname, im.size, os.path.getsize(path))

    save(base, "atlas_basecolor.jpg", 90)
    save(nrm, "atlas_normal.jpg", 92)
    save(orm, "atlas_orm.jpg", 88)
    save(emi, "atlas_emission.jpg", 85)

    # 记录单元 UV 映射，供构建脚本使用
    with open(os.path.join(OUT, "cells.txt"), "w", encoding="utf-8") as f:
        for k, (c, r) in CELLS.items():
            f.write("%s %d %d\n" % (k, c, r))
    return 0


if __name__ == "__main__":
    sys.exit(main())
