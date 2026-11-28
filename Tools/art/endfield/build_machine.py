# -*- coding: utf-8 -*-
"""S41b：按机器 id 生成 LOD0 / LOD1 GLB 与统计 JSON（在 blender.exe --background 内运行）。

用法：
  blender.exe --background --factory-startup --python build_machine.py -- --id furnace --out <dir> [--variant t2]
输出：<out>\\SM_<name>_LOD0.glb、SM_<name>_LOD1.glb、<out>\\_stats\\<name>.json
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bpy  # noqa: E402,F401
import endfield_lib as L  # noqa: E402
import machines_endfield as M  # noqa: E402


def parse_args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    opts = {"id": None, "out": None, "variant": ""}
    i = 0
    while i < len(argv):
        k = argv[i]
        if k == "--id":
            opts["id"] = argv[i + 1]; i += 2
        elif k == "--out":
            opts["out"] = argv[i + 1]; i += 2
        elif k == "--variant":
            opts["variant"] = argv[i + 1]; i += 2
        else:
            i += 1
    if not opts["id"] or not opts["out"]:
        raise SystemExit("need --id and --out")
    return opts


def main():
    o = parse_args()
    mid = o["id"]
    fw, fh, cn, fn = M.MACHINES[mid]
    variant = "t2" if o["variant"] == "t2" else ""
    name = mid + ("_2" if variant else "")
    out = o["out"]
    budget = {0: 9000 if variant else 6000, 1: 1500}
    result = {"id": name, "base_id": mid, "name_cn": cn, "variant": variant or "t1",
              "footprint_cells": [fw, fh], "tile_m": 1.0, "inset_m": 0.05,
              "footprint_xy_m": None, "lods": {}}
    for lod in (0, 1):
        L.clear_objects()
        b = L.Builder(mid, fw, fh, lod=lod, variant=variant)
        fn(b)
        obj = b.finalize("SM_%s_LOD%d" % (name, lod))
        st = L.mesh_stats(obj)
        path = os.path.join(out, "SM_%s_LOD%d.glb" % (name, lod))
        L.export_glb(obj, path)
        st["file"] = os.path.basename(path)
        st["bytes"] = os.path.getsize(path)
        st["sha256"] = L.sha256(path)
        st["detail_parts_skipped"] = b.n_detail_skipped
        st["budget_tris"] = budget[lod]
        st["within_budget"] = st["tris"] <= budget[lod]
        result["lods"]["LOD%d" % lod] = st
        result["footprint_xy_m"] = [round(b.W, 3), round(b.D, 3)]
        print("HEADLESS_STAT", name, lod, st["tris"], st["nonmanifold_edges"], st["boundary_edges"], st["bytes"])
    L.write_json(os.path.join(out, "_stats", "%s.json" % name), result)
    return 0


if __name__ == "__main__":
    sys.exit(main())
