# -*- coding: utf-8 -*-
"""S41b：第二进程重新导入 GLB 校验（三角数 / 材质数 / 包围盒 / UV / 颜色属性）。

blender.exe --background --factory-startup --python verify_glb.py -- --glb <path> --out <json>
"""
import json
import os
import sys

import bpy
from mathutils import Vector


def parse():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    o = {"glb": None, "out": None}
    i = 0
    while i < len(argv):
        if argv[i] in ("--glb", "--out"):
            o[argv[i][2:]] = argv[i + 1]
            i += 2
        else:
            i += 1
    return o


def main():
    o = parse()
    for ob in list(bpy.data.objects):
        bpy.data.objects.remove(ob, do_unlink=True)
    bpy.ops.import_scene.gltf(filepath=o["glb"])
    meshes = [ob for ob in bpy.data.objects if ob.type == "MESH"]
    tris = 0
    mats = []
    uv = True
    colors = []
    lo = Vector((1e9, 1e9, 1e9))
    hi = Vector((-1e9, -1e9, -1e9))
    for ob in meshes:
        me = ob.data
        me.calc_loop_triangles()
        tris += len(me.loop_triangles)
        for m in me.materials:
            if m and m.name not in mats:
                mats.append(m.name)
        uv = uv and bool(me.uv_layers)
        colors += [a.name for a in me.color_attributes]
        for c in ob.bound_box:
            w = ob.matrix_world @ Vector(c)
            lo = Vector((min(lo.x, w.x), min(lo.y, w.y), min(lo.z, w.z)))
            hi = Vector((max(hi.x, w.x), max(hi.y, w.y), max(hi.z, w.z)))
    res = {
        "glb": os.path.basename(o["glb"]),
        "mesh_objects": len(meshes),
        "tris": tris,
        "material_names": mats,
        "material_count": len(mats),
        "uv_present": uv,
        "color_attributes": sorted(set(colors)),
        "bbox_min_m": [round(lo.x, 4), round(lo.y, 4), round(lo.z, 4)],
        "bbox_max_m": [round(hi.x, 4), round(hi.y, 4), round(hi.z, 4)],
        "size_m": [round(hi.x - lo.x, 4), round(hi.y - lo.y, 4), round(hi.z - lo.z, 4)],
    }
    os.makedirs(os.path.dirname(o["out"]), exist_ok=True)
    with open(o["out"], "w", encoding="utf-8") as f:
        json.dump(res, f, ensure_ascii=False, indent=1)
    print("HEADLESS_VERIFY", json.dumps(res, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
