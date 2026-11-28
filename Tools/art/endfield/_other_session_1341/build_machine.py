# -*- coding: utf-8 -*-
"""S41b：按机器 id 生成 LOD0 / LOD1 GLB 与统计 JSON（在 blender.exe --background 内运行）。

用法：
  blender.exe --background --factory-startup --python build_machine.py -- --id furnace --out E:\\gameset\\Art\\MachineDesigns\\endfield --stats E:\\gameset\\Tools\\art\\endfield\\_stats
输出：<out>\\SM_<id>_LOD0.glb、SM_<id>_LOD1.glb；<stats>\\<id>_build.json
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bpy  # noqa: E402
import endfield_lib as L  # noqa: E402
import machines_endfield as M  # noqa: E402

BUDGET = {0: 6000, 1: 1500}


def parse_args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    o = {"id": None, "out": None, "stats": None}
    i = 0
    while i < len(argv):
        k = argv[i]
        if k in ("--id", "--out", "--stats"):
            o[k[2:]] = argv[i + 1]
            i += 2
        else:
            i += 1
    if not o["id"] or not o["out"] or not o["stats"]:
        raise SystemExit("need --id --out --stats")
    if o["id"] not in M.MACHINES:
        raise SystemExit("id not built in this round: " + o["id"])
    return o


def main():
    o = parse_args()
    mid = o["id"]
    fw, fh, cn, fn = M.MACHINES[mid]
    base_w, base_d = M.BASE_OUTER[mid]
    mats = L.make_machine_materials()
    result = {"id": mid, "name_cn": cn, "footprint_cells": [fw, fh], "tile_m": 1.0, "inset_m": 0.05,
              "footprint_xy_m": None, "material_packs": [L.PACKS["metal032"], L.PACKS["metal064"]],
              "lods": {}}
    for lod in (0, 1):
        L.clear_objects()
        b = L.EFMesh(lod, fw, fh, base_w - 0.10, base_d - 0.10)
        fn(b)
        obj = b.finalize("SM_%s_LOD%d" % (mid, lod), mats)
        st = L.mesh_stats(obj)
        path = os.path.join(o["out"], "SM_%s_LOD%d.glb" % (mid, lod))
        L.export_glb(obj, path)
        st["file"] = os.path.basename(path)
        st["bytes"] = os.path.getsize(path)
        st["sha256"] = L.sha256(path)
        st["detail_parts_skipped"] = b.n_skipped
        st["budget_tris"] = BUDGET[lod]
        st["within_budget"] = st["tris"] <= BUDGET[lod]
        result["lods"]["LOD%d" % lod] = st
        result["footprint_xy_m"] = [round(b.W, 3), round(b.D, 3)]
        print("HEADLESS_STAT", mid, lod, st["tris"], st["nonmanifold_edges"], st["boundary_edges"],
              st["bytes"], st["yellow_area_ratio"])
    L.write_json(os.path.join(o["stats"], "%s_build.json" % mid), result)
    return 0


if __name__ == "__main__":
    sys.exit(main())
