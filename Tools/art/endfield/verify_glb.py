# -*- coding: utf-8 -*-
"""S41b：独立进程重新导入 GLB 校验（三角数、包围盒、材质数、贴图、UV、非流形）。

blender.exe --background --factory-startup --python verify_glb.py -- --dir <目录> --out <json>
每个文件在干净场景中导入，互不影响。
"""
import json
import os
import sys

import bmesh
import bpy
from mathutils import Vector


def parse():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    o = {"dir": None, "out": None}
    i = 0
    while i < len(argv):
        if argv[i] == "--dir":
            o["dir"] = argv[i + 1]; i += 2
        elif argv[i] == "--out":
            o["out"] = argv[i + 1]; i += 2
        else:
            i += 1
    if not o["dir"] or not o["out"]:
        raise SystemExit("need --dir and --out")
    return o


def verify_one(path):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=path)
    meshes = [ob for ob in bpy.context.scene.objects if ob.type == "MESH"]
    tris = 0
    nonman = 0
    boundary = 0
    mats = []
    imgs = []
    uv_ok = True
    faces_ngon = 0
    lo = Vector((1e9, 1e9, 1e9))
    hi = Vector((-1e9, -1e9, -1e9))
    for ob in meshes:
        me = ob.data
        me.calc_loop_triangles()
        tris += len(me.loop_triangles)
        uv_ok = uv_ok and bool(me.uv_layers)
        for m in me.materials:
            if m and m.name not in mats:
                mats.append(m.name)
            if m and m.use_nodes:
                for n in m.node_tree.nodes:
                    if n.type == "TEX_IMAGE" and n.image and n.image.name not in imgs:
                        imgs.append(n.image.name)
        bm = bmesh.new()
        bm.from_mesh(me)
        nonman += sum(1 for e in bm.edges if len(e.link_faces) > 2)
        boundary += sum(1 for e in bm.edges if len(e.link_faces) == 1)
        faces_ngon += sum(1 for f in bm.faces if len(f.verts) > 4)
        bm.free()
        for v in me.vertices:
            w = ob.matrix_world @ v.co
            lo = Vector((min(lo.x, w.x), min(lo.y, w.y), min(lo.z, w.z)))
            hi = Vector((max(hi.x, w.x), max(hi.y, w.y), max(hi.z, w.z)))
    return {
        "file": os.path.basename(path),
        "bytes": os.path.getsize(path),
        "mesh_objects": len(meshes),
        "tris": tris,
        "nonmanifold_edges": nonman,
        "boundary_edges": boundary,
        "ngon_faces": faces_ngon,
        "uv_present": uv_ok,
        "material_names": mats,
        "image_textures": imgs,
        "bbox_min_xyz": [round(lo.x, 4), round(lo.y, 4), round(lo.z, 4)],
        "bbox_max_xyz": [round(hi.x, 4), round(hi.y, 4), round(hi.z, 4)],
        "size_xyz": [round(hi.x - lo.x, 4), round(hi.y - lo.y, 4), round(hi.z - lo.z, 4)],
    }


def main():
    o = parse()
    files = sorted(f for f in os.listdir(o["dir"]) if f.startswith("SM_") and f.endswith(".glb"))
    res = []
    for f in files:
        r = verify_one(os.path.join(o["dir"], f))
        res.append(r)
        print("HEADLESS_VERIFY", r["file"], r["tris"], r["nonmanifold_edges"], r["material_names"], len(r["image_textures"]))
    with open(o["out"], "w", encoding="utf-8") as fp:
        json.dump(res, fp, ensure_ascii=False, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
