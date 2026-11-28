# -*- coding: utf-8 -*-
"""S41b：汇总 manifest.json 与 endfield_contact_sheet.png（bundled python，UTF-8）。

输入：Art/MachineDesigns/endfield/_stats/*.json（build）、_stats/verify.json（独立重导入校验）、预览 PNG。
输出：Art/MachineDesigns/endfield/manifest.json、endfield_contact_sheet.png
"""
import glob
import hashlib
import json
import os
import sys

from PIL import Image, ImageDraw, ImageFont

OUT = r"E:\gameset\Art\MachineDesigns\endfield"
ATLAS = r"E:\gameset\Tools\art\endfield\_cache\atlas"

SOURCES = {
    "body": "ambientCG Concrete034 (CC0, acg_Concrete034_2K) — 偏差：PaintedMetal016 涂装为黄黑斜纹，不作主体白漆",
    "frame": "ambientCG Metal032 (CC0, acg_Metal032_2K)",
    "pipe": "ambientCG Metal064 (CC0, acg_Metal064_2K)",
    "grille": "ambientCG CorrugatedSteel009 (CC0, acg_CorrugatedSteel009_2K)",
    "plinth": "ambientCG Concrete042C (CC0, acg_Concrete042C_2K)",
    "signal": "ambientCG PaintedMetal016 亮度纹理 × 柠檬黄 #F2D21B (CC0, acg_PaintedMetal016_2K)",
    "hazard": "ambientCG PaintedMetal016 原始黄黑斜纹涂装 (CC0, acg_PaintedMetal016_2K)",
    "screen": "ambientCG SolarPanel003 (CC0, acg_SolarPanel003_2K) + 青色 emission",
}


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for c in iter(lambda: f.read(1 << 20), b""):
            h.update(c)
    return h.hexdigest()


def main():
    stats = {}
    for p in sorted(glob.glob(os.path.join(OUT, "_stats", "*.json"))):
        if os.path.basename(p) == "verify.json":
            continue
        d = json.load(open(p, encoding="utf-8"))
        stats[d["id"]] = d
    verify = {v["file"]: v for v in json.load(open(os.path.join(OUT, "_stats", "verify.json"), encoding="utf-8"))}

    machines = []
    for mid, d in stats.items():
        entry = {
            "defid": d["id"],
            "base_id": d["base_id"],
            "name_cn": d["name_cn"],
            "variant": d["variant"],
            "footprint_cells": d["footprint_cells"],
            "footprint_xy_m_after_inset": d["footprint_xy_m"],
            "tile_m": d["tile_m"],
            "inset_m_per_side": d["inset_m"],
            "lods": {},
            "preview": "SM_%s_preview.png" % d["id"],
            "preview_sha256": sha(os.path.join(OUT, "SM_%s_preview.png" % d["id"])),
        }
        for lk, ld in d["lods"].items():
            v = verify.get(ld["file"], {})
            entry["lods"][lk] = {
                "file": ld["file"],
                "bytes": ld["bytes"],
                "sha256": ld["sha256"],
                "tris_build": ld["tris"],
                "tris_reimport": v.get("tris"),
                "budget_tris": ld["budget_tris"],
                "within_budget": ld["within_budget"],
                "nonmanifold_edges_build": ld["nonmanifold_edges"],
                "nonmanifold_edges_reimport": v.get("nonmanifold_edges"),
                "ngon_faces_reimport": v.get("ngon_faces"),
                "uv_present": v.get("uv_present"),
                "material_slots": 1,
                "materials": v.get("material_names"),
                "image_textures": v.get("image_textures"),
                "bbox_min_xyz": v.get("bbox_min_xyz"),
                "bbox_max_xyz": v.get("bbox_max_xyz"),
                "size_xyz_m": v.get("size_xyz"),
                "detail_parts_skipped": ld["detail_parts_skipped"],
            }
        machines.append(entry)

    manifest = {
        "task": "S41b 终末地风格机器重建",
        "units": "meter; Z up; origin at bottom-face center; glTF export is Y-up",
        "tile_source": "Source/FactorySim/Core/World/ChunkCoord.h:14 TileSizeMeters=1; SimRuntime.h:36 TileSizeCm=100",
        "machines_data": "Data/machines.json (footprint)",
        "material_atlas": {
            "file_set": ["atlas_basecolor.jpg", "atlas_normal.jpg", "atlas_orm.jpg", "atlas_emission.jpg"],
            "size_px": [4096, 2048],
            "cells_1024": {k: "col %d row %d" % (v[0], v[1]) for k, v in {
                "body": (0, 1), "frame": (1, 1), "pipe": (2, 1), "grille": (3, 1),
                "plinth": (0, 0), "signal": (1, 0), "hazard": (2, 0), "screen": (3, 0)}.items()},
            "cell_sources": SOURCES,
            "sha256": {f: sha(os.path.join(ATLAS, f)) for f in
                       ["atlas_basecolor.jpg", "atlas_normal.jpg", "atlas_orm.jpg", "atlas_emission.jpg"]},
            "material_slots_per_model": 1,
        },
        "machines": machines,
    }
    with open(os.path.join(OUT, "manifest.json"), "w", encoding="utf-8") as f:
        json.dump(manifest, f, ensure_ascii=False, indent=1)
    print("manifest machines:", len(machines))

    # 接触表：8 台 LOD0 预览 4×2
    cell = 400
    cols, rows = 4, 2
    sheet = Image.new("RGB", (cols * cell, rows * (cell + 34)), (40, 40, 40))
    draw = ImageDraw.Draw(sheet)
    try:
        font = ImageFont.truetype("msyh.ttc", 22)
    except OSError:
        font = ImageFont.load_default()
    t1 = [m for m in machines if m["variant"] == "t1"]
    for i, m in enumerate(t1):
        x = (i % cols) * cell
        y = (i // cols) * (cell + 34)
        im = Image.open(os.path.join(OUT, m["preview"])).convert("RGB").resize((cell, cell), Image.LANCZOS)
        sheet.paste(im, (x, y + 34))
        draw.text((x + 8, y + 6), "%s  %s" % (m["defid"], m["name_cn"]), fill=(242, 210, 27), font=font)
    sheet.save(os.path.join(OUT, "endfield_contact_sheet.png"))
    print("contact sheet ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
