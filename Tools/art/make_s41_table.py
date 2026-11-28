# -*- coding: utf-8 -*-
"""S41：把「DefId → 真实资产零件组合」生成 C++ 表 + 报告表。

输入：build/s40c/manifest.json（S40c 已导入的 13 套 Poly Haven）、
      build/s41/manifest.json（S41 新导入的 5 套 Poly Haven + 5 件 Kenney）。
输出：build/s41/mapping.json、build/s41/machine_art_table.inc、build/s41/mapping.md

零件摆放规则（和 FactoryWorldView.cpp 的约定一致）：
  机器局部坐标原点 = 占地中心、Z = 地面。
  资产 pivot 不在底面中心，所以 offset = 设计偏移 - 缩放后的 bbox 中心(XY) / bbox 底面(Z)。
"""

import json
import os

PROJ = r"E:\gameset"
S40C = os.path.join(PROJ, "build", "s40c", "manifest.json")
S41 = os.path.join(PROJ, "build", "s41", "manifest.json")
OUT_JSON = os.path.join(PROJ, "build", "s41", "mapping.json")
OUT_INC = os.path.join(PROJ, "build", "s41", "machine_art_table.inc")
OUT_MD = os.path.join(PROJ, "build", "s41", "mapping.md")

# (源:键, 网格名, 缩放 XYZ, 设计偏移 cm(XYZ), 零件自转 yaw)
# 缩放是相对资产原始 cm 尺寸；设计偏移以「占地中心 + 地面」为原点。
COMPS = {
    "miner": [
        ("s40c:industrial_storage_cart", "industrial_storage_cart", (1.10, 1.10, 1.10), (0, 0, 0), 0),
    ],
    "furnace": [
        ("s40c:propane_tank", "propane_tank", (2.6, 2.6, 2.6), (-30, 0, 0), 0),
        ("s41:modular_pipes_plastic_01", "pvc_ball_valve", (1.0, 1.0, 1.0), (58, 0, 16), 0),
    ],
    "assembler": [
        ("s40c:industrial_pastic_container", "industrial_pastic_container", (3.4, 3.0, 3.2), (0, 0, 0), 0),
    ],
    "crusher": [
        ("s40c:old_military_compressor", "old_military_compressor", (1.15, 1.15, 1.15), (0, 0, 0), 90),
    ],
    "foundry": [
        ("s40c:small_lpg_tank", "small_lpg_tank", (3.2, 3.2, 3.0), (-45, 0, 0), 0),
        ("s40c:modular_airduct_circular_01", "modular_airduct_circular_fan", (2.0, 2.0, 2.0), (55, -105, 40), 90),
    ],
    "chemical_plant": [
        ("s40c:small_lpg_tank", "small_lpg_tank", (2.6, 2.6, 2.6), (-55, 0, 0), 0),
        ("s40c:modular_airduct_circular_01", "modular_airduct_circular_double", (1.5, 1.5, 1.5), (85, 0, 62), 0),
        ("s41:modular_pipes_plastic_01", "straight_pvc_pipe_01", (1.6, 4.0, 4.0), (58, 84, 30), 0),
    ],
    "inserter": [
        ("s41:industrial_microscope", "industrial_microscope", (1.4, 1.4, 1.4), (0, 0, 0), 0),
    ],
    "generator": [
        ("s41:portable_generator", "portable_generator", (2.9, 2.9, 2.6), (0, 0, 0), 0),
    ],
    "power_pole": [
        ("s41:modular_electricity_poles", "pole_large", (1.6, 1.6, 0.357), (0, 0, 0), 0),
        ("s41:modular_electricity_poles", "insulator_cable_01", (1.0, 1.0, 1.0), (0, 0, 232), 0),
    ],
    "storage_tank": [
        ("s40c:small_lpg_tank", "small_lpg_tank", (2.8, 2.8, 2.7), (0, 0, 0), 0),
        ("s41:modular_pipes_plastic_01", "straight_pvc_pipe_01", (1.4, 3.2, 3.2), (0, -66, 26), 0),
    ],
    "chest": [
        ("s40c:wooden_crate_02", "wooden_crate_02_crate", (0.85, 0.80, 0.95), (0, 0, 0), 0),
        ("s40c:wooden_crate_02", "wooden_crate_02_lid", (0.85, 0.80, 0.95), (0, 0, 40), 0),
    ],
    "lab": [
        ("s41:industrial_microscope", "industrial_microscope", (2.2, 2.4, 2.2), (-50, 0, 0), 0),
        ("s40c:industrial_pastic_container", "industrial_pastic_container", (2.2, 2.2, 2.2), (72, 0, 0), 0),
    ],
    "gun_turret": [
        ("s40c:barrel_03", "barrel_03", (0.72, 0.72, 0.85), (0, 0, 0), 0),
        ("s40c:modular_industrial_pipes_01", "modular_industrial_pipes_01_pipe07", (0.9, 0.9, 0.9), (0, 0, 78), 0),
    ],
    "wall": [
        ("s41:modular_airduct_rectangular_01", "modular_airduct_rectangular_01_single_01", (1.5, 0.35, 4.9), (0, 0, 0), 0),
    ],
    "assembler_2": [
        ("s40c:industrial_pastic_container", "industrial_pastic_container", (4.2, 3.8, 3.6), (0, 0, 0), 0),
        ("s41:modular_airduct_rectangular_01", "modular_airduct_rectangular_01_double_01", (1.2, 1.2, 1.2), (0, 0, 0), 0),
        ("s41:modular_pipes_plastic_01", "straight_pvc_pipe_01", (1.6, 4.0, 4.0), (-120, 0, 26), 90),
    ],
    "furnace_2": [
        ("s40c:propane_tank", "propane_tank", (3.8, 3.8, 3.6), (0, 0, 0), 0),
        ("s40c:modular_industrial_pipes_01", "modular_industrial_pipes_01_pipe04", (1.3, 1.3, 1.3), (-92, 0, 0), 0),
        ("s40c:modular_airduct_circular_01", "modular_airduct_circular_fan", (1.8, 1.8, 1.8), (0, -118, 45), 90),
    ],
    "crusher_2": [
        ("s40c:old_military_compressor", "old_military_compressor", (1.7, 1.75, 1.9), (0, 0, 0), 90),
        ("s40c:ladder_sectioned_01", "ladder_section_03", (1.1, 1.1, 1.1), (0, -140, 0), 0),
    ],
    "storage_tank_2": [
        ("s40c:small_lpg_tank", "small_lpg_tank", (4.0, 4.0, 3.9), (-30, 0, 0), 0),
        ("s40c:propane_tank", "propane_tank", (2.6, 2.6, 2.6), (105, 0, 0), 0),
    ],
    "chemical_plant_2": [
        ("s40c:small_lpg_tank", "small_lpg_tank", (3.6, 3.6, 3.4), (-70, 0, 0), 0),
        ("s40c:modular_airduct_circular_01", "modular_airduct_circular_triple", (1.8, 1.8, 1.8), (70, 0, 78), 0),
        ("s41:modular_pipes_plastic_01", "straight_pvc_pipe_01", (2.0, 5.0, 5.0), (0, 118, 20), 0),
    ],
    "refinery": [
        ("s40c:small_lpg_tank", "small_lpg_tank", (4.2, 4.2, 4.0), (-40, 0, 0), 0),
        ("s40c:modular_industrial_pipes_01", "modular_industrial_pipes_01_pipe08", (2.5, 2.5, 2.5), (0, -150, 0), 0),
        ("s40c:modular_airduct_circular_01", "modular_airduct_circular_triple", (2.0, 2.0, 2.0), (140, 0, 55), 0),
    ],
    "splitter": [("kenney:conveyor-junction-t", "conveyor-junction-t", (1.0, 1.0, 1.0), (0, 0, 0), 0)],
    "merger": [("kenney:conveyor-cross", "conveyor-cross", (1.0, 1.0, 1.0), (0, 0, 0), 0)],
}

BELTS = [
    ("s41 belt_t1", "kenney:conveyor", "conveyor", (1.0, 1.0, 1.0), (0, 0, 0), 0),
    ("s41 belt_t2", "kenney:conveyor-stripe", "conveyor-stripe", (1.0, 1.0, 1.0), (0, 0, 0), 0),
    ("s41 belt_t3", "kenney:conveyor-bars", "conveyor-bars", (1.0, 1.0, 1.0), (0, 0, 0), 0),
]


def load():
    m40 = json.load(open(S40C, encoding="utf-8"))["machines"]
    m41 = json.load(open(S41, encoding="utf-8"))["assets"]
    by_key = {}
    for key, rows in m40.items():
        by_key["s40c:" + key] = {"path_root": "/Game/S40c/Machines/" + key,
                                 "rows": {r["name"].split(".", 1)[-1]: r for r in rows}}
    for key, info in m41.items():
        short = key[7:] if key.startswith("kenney_") else key
        src = "kenney:" + short if key.startswith("kenney_") else "s41:" + key
        by_key[src] = {"path_root": info["ue_path"],
                       "rows": {r["name"].split(".", 1)[-1]: r for r in info["meshes"]}}
    return by_key


def resolve(by_key, ref, mesh):
    src, key = ref.split(":", 1)
    ent = by_key.get(ref)
    if ent is None:
        raise SystemExit("unknown source ref %s" % ref)
    row = ent["rows"].get(mesh)
    if row is None:
        raise SystemExit("%s has no mesh %s; have %s" % (ref, mesh, sorted(ent["rows"])[:12]))
    return row


def part_numbers(row, scale, design_off, yaw):
    mn, mx = row["min"], row["max"]
    cx, cy = (mn[0] + mx[0]) * 0.5, (mn[1] + mx[1]) * 0.5
    off = [round(design_off[0] - cx * scale[0], 1),
           round(design_off[1] - cy * scale[1], 1),
           round(design_off[2] - mn[2] * scale[2], 1)]
    size_cm = [round((mx[i] - mn[i]) * scale[i], 1) for i in range(3)]
    return off, size_cm


def load_footprints():
    import json as _json
    defs = _json.load(open(os.path.join(PROJ, "Data", "machines.json"), encoding="utf-8"))["machines"]
    return {d["id"]: (int(d["footprint"]["width"]), int(d["footprint"]["height"])) for d in defs}


def fit_parts(rows, footprint):
    """把零件收进占地内：超宽就等比缩小，再把设计中心夹回可用范围。

    - 可用盒 = 占地 ±(W*50-6) cm，留 6 cm 缝隙，避免相邻机器零件互穿。
    - 缩放只缩不放，保持用户给的相对比例；z 不动（底部贴地在 part_numbers 里保证）。
    """
    w, h = footprint
    avail_x = w * 50.0 - 6.0
    avail_y = h * 50.0 - 6.0
    for p in rows:
        row = p["_row"]
        mn, mx = row["min"], row["max"]
        sc = list(p["scale"])
        c = list(p["center"])
        ex = (mx[0] - mn[0]) * sc[0]
        ey = (mx[1] - mn[1]) * sc[1]
        factor = 1.0
        if ex > 2.0 * avail_x and ex > 1e-6:
            factor = min(factor, 2.0 * avail_x / ex)
        if ey > 2.0 * avail_y and ey > 1e-6:
            factor = min(factor, 2.0 * avail_y / ey)
        if factor < 1.0:
            sc = [round(v * factor, 3) for v in sc]
            ex *= factor
            ey *= factor
        c[0] = round(max(-avail_x + ex * 0.5, min(avail_x - ex * 0.5, c[0])), 1)
        c[1] = round(max(-avail_y + ey * 0.5, min(avail_y - ey * 0.5, c[1])), 1)
        off, size_cm = part_numbers(row, sc, c, p["yaw"])
        p["scale"] = sc
        p["center"] = c
        p["offset"] = off
        p["size_cm"] = size_cm
        p["shrunk"] = round(factor, 3)


def build(by_key):
    footprints = load_footprints()
    mapping = {}
    for key, parts in COMPS.items():
        rows = []
        for ref, mesh, scale, doff, yaw in parts:
            row = resolve(by_key, ref, mesh)
            off, size_cm = part_numbers(row, scale, doff, yaw)
            rows.append({"asset": row["path"], "mesh": row["name"], "source": ref,
                         "scale": list(scale), "offset": off, "center": list(doff), "yaw": yaw,
                         "tris": row["tris"], "lod1": row.get("lod1_tris"),
                         "size_cm": size_cm,
                         "native_size": [round(row["max"][i] - row["min"][i], 1) for i in range(3)],
                         "_row": row})
        fit_parts(rows, footprints.get(key, (3, 3)))
        for r in rows:
            r.pop("_row", None)
        mapping[key] = {"parts": rows, "tris": sum(r["tris"] for r in rows)}
    belts = []
    for label, ref, mesh, scale, doff, yaw in BELTS:
        row = resolve(by_key, ref, mesh)
        off, size_cm = part_numbers(row, scale, doff, yaw)
        belts.append({"label": label, "asset": row["path"], "mesh": row["name"],
                      "scale": list(scale), "offset": off, "center": list(doff), "yaw": yaw,
                      "tris": row["tris"], "size_cm": size_cm})
    return mapping, belts


def emit_cpp(mapping, belts):
    lines = []
    lines.append("\t// ==== S41 machine art table (generated by Tools/art/make_s41_table.py) ====")
    lines.append("\t// 零件数 ≤ MachineArtMaxParts；Asset 为空即截断。")
    for key, info in mapping.items():
        lines.append("\t{TEXT(\"%s\")," % key)
        lines.append("\t {")
        for p in info["parts"]:
            lines.append("\t  {TEXT(\"%s\")," % p["asset"])
            lines.append("\t   FVector(%.3ff, %.3ff, %.3ff), FVector(%.1ff, %.1ff, %.1ff), %.1ff},"
                         % (p["scale"][0], p["scale"][1], p["scale"][2],
                            p["offset"][0], p["offset"][1], p["offset"][2], p["yaw"]))
        for _ in range(3 - len(info["parts"])):
            lines.append("\t  {nullptr, FVector::OneVector, FVector::ZeroVector, 0.0f},")
        lines.append("\t }},")
    lines.append("\t// ==== S41 belt art table ====")
    for b in belts:
        lines.append("\t// %s" % b["label"])
        lines.append("\t{TEXT(\"%s\")," % b["asset"])
        lines.append("\t FVector(%.3ff, %.3ff, %.3ff), FVector(%.1ff, %.1ff, %.1ff), %.1ff},"
                     % (b["scale"][0], b["scale"][1], b["scale"][2],
                        b["offset"][0], b["offset"][1], b["offset"][2], b["yaw"]))
    return "\n".join(lines)


def emit_md(mapping, belts):
    out = []
    out.append("| DefId | Key | 零件（真实 CC0 资产） | 面数 | 缩放 | 局部偏移 cm | 尺寸 cm |")
    out.append("| --- | --- | --- | --- | --- | --- | --- |")
    import json as _json
    defs = _json.load(open(os.path.join(PROJ, "Data", "machines.json"), encoding="utf-8"))["machines"]
    index = {}
    for i, m in enumerate(defs):
        index.setdefault(m["id"], i)
    for key, info in mapping.items():
        names = "<br>".join("%s（%s）" % (p["mesh"], p["source"]) for p in info["parts"])
        scales = "<br>".join("×%s" % ("/".join("%.2f" % v for v in p["scale"])) for p in info["parts"])
        offs = "<br>".join("(%s)" % ", ".join("%.0f" % v for v in p["offset"]) for p in info["parts"])
        sizes = "<br>".join("%.0f×%.0f×%.0f" % tuple(p["size_cm"]) for p in info["parts"])
        out.append("| %d | %s | %s | %d | %s | %s | %s |" %
                   (index.get(key, -1), key, names, info["tris"], scales, offs, sizes))
    for b in belts:
        out.append("| — | %s | %s（%s） | %d | ×%s | (%s) | %.0f×%.0f×%.0f |" %
                   (b["label"], b["mesh"], b["asset"].split("/")[-1], b["tris"],
                    "/".join("%.2f" % v for v in b["scale"]),
                    ", ".join("%.0f" % v for v in b["offset"]), b["size_cm"][0], b["size_cm"][1],
                    b["size_cm"][2]))
    return "\n".join(out)



def check_bounds(mapping):
    """零件必须落在占地范围内（机器局部坐标 ±W*50 / ±H*50），否则会压到隔壁机器。"""
    defs = json.load(open(os.path.join(PROJ, "Data", "machines.json"), encoding="utf-8"))["machines"]
    foot = {m["id"]: (m["footprint"]["width"], m["footprint"]["height"]) for m in defs}
    bad = []
    for key, info in mapping.items():
        w, h = foot.get(key, (0, 0))
        if not w:
            continue
        for p in info["parts"]:
            hx, hy = w * 50.0, h * 50.0
            x0, x1 = p["center"][0] - p["size_cm"][0] * 0.5, p["center"][0] + p["size_cm"][0] * 0.5
            y0, y1 = p["center"][1] - p["size_cm"][1] * 0.5, p["center"][1] + p["size_cm"][1] * 0.5
            if x0 < -hx or x1 > hx or y0 < -hy or y1 > hy:
                bad.append("%-17s %-34s x[%6.0f,%6.0f] y[%6.0f,%6.0f] 需在 ±%.0f/±%.0f"
                           % (key, p["mesh"].split(".")[0], x0, x1, y0, y1, hx, hy))
            if p["center"][2] < -1.0:
                bad.append("%-17s %-34s 底面 Z=%.0f 沉到地下" % (key, p["mesh"].split(".")[0], p["center"][2]))
            if p["size_cm"][2] < 8.0:
                bad.append("%-17s %-34s 高仅 %.1f cm" % (key, p["mesh"].split(".")[0], p["size_cm"][2]))
    return bad
def main():
    by_key = load()
    mapping, belts = build(by_key)
    payload = {"machines": mapping, "belts": belts}
    with open(OUT_JSON, "w", encoding="utf-8") as fh:
        json.dump(payload, fh, ensure_ascii=False, indent=1)
    with open(OUT_INC, "w", encoding="utf-8") as fh:
        fh.write(emit_cpp(mapping, belts))
    with open(OUT_MD, "w", encoding="utf-8") as fh:
        fh.write(emit_md(mapping, belts))
    bad = check_bounds(mapping)
    for line in bad:
        print("  !! " + line)
    total = sum(v["tris"] for v in mapping.values())
    print("machines=%d parts=%d tris=%d belts=%d"
          % (len(mapping), sum(len(v["parts"]) for v in mapping.values()), total, len(belts)))
    for key, info in mapping.items():
        print("  %-18s parts=%d tris=%6d  %s" % (key, len(info["parts"]), info["tris"],
                                                 " + ".join(p["mesh"] for p in info["parts"])))


main()
