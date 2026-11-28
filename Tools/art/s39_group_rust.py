"""Probe 2: use the plugin's Rust DLL directly (background-safe) to compute island collision groups."""
import ctypes
import json
import time
from pathlib import Path

import bpy
import numpy as np

PLUGIN = Path(r"C:\Users\user\AppData\Roaming\Blender Foundation\Blender\4.5\extensions\blender_org\separate_by_collision")
SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = Path(r"E:\gameset\Art\TripoAssets\S39\strip")
OUT.mkdir(parents=True, exist_ok=True)


class CMesh(ctypes.Structure):
    _fields_ = [
        ("verts", ctypes.POINTER(ctypes.c_float)),
        ("verts_len", ctypes.c_uint32),
        ("edges", ctypes.POINTER(ctypes.c_uint32)),
        ("edges_len", ctypes.c_uint32),
        ("tris", ctypes.POINTER(ctypes.c_uint32)),
        ("tris_len", ctypes.c_uint32),
    ]


class CGroups(ctypes.Structure):
    _fields_ = [
        ("verts_inds", ctypes.POINTER(ctypes.c_uint32)),
        ("verts_inds_len", ctypes.c_uint32),
        ("offsets", ctypes.POINTER(ctypes.c_uint32)),
        ("offsets_len", ctypes.c_uint32),
    ]


lib = ctypes.CDLL(str(PLUGIN / "bin" / "collisions.dll"))
lib.calculate_groups.argtypes = [ctypes.POINTER(CMesh), ctypes.c_float, ctypes.c_bool]
lib.calculate_groups.restype = CGroups
lib.free_cgroups.argtypes = [CGroups]
lib.free_cgroups.restype = None

for ob in list(bpy.data.objects):
    bpy.data.objects.remove(ob, do_unlink=True)

bpy.ops.import_scene.gltf(filepath=SRC)
meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
ob = max(meshes, key=lambda o: len(o.data.vertices))
me = ob.data
me.calc_loop_triangles()
print("VERTS", len(me.vertices), "TRIS", len(me.loop_triangles), "POLYS", len(me.polygons))

verts = np.array([v.co for v in me.vertices], dtype=np.float32).flatten()
edges = np.array([e.vertices for e in me.edges], dtype=np.uint32).flatten()
tris = np.array([t.vertices for t in me.loop_triangles], dtype=np.uint32).flatten()

c_mesh = CMesh()
c_mesh.verts = verts.ctypes.data_as(ctypes.POINTER(ctypes.c_float))
c_mesh.verts_len = len(verts)
c_mesh.edges = edges.ctypes.data_as(ctypes.POINTER(ctypes.c_uint32))
c_mesh.edges_len = len(edges)
c_mesh.tris = tris.ctypes.data_as(ctypes.POINTER(ctypes.c_uint32))
c_mesh.tris_len = len(tris)

report = {}
for radius in (0.0005, 0.002, 0.005, 0.01, 0.02, 0.04, 0.08):
    t0 = time.time()
    groups = lib.calculate_groups(ctypes.byref(c_mesh), ctypes.c_float(radius), ctypes.c_bool(True))
    flat = [groups.verts_inds[i] for i in range(groups.verts_inds_len)]
    offsets = [groups.offsets[i] for i in range(groups.offsets_len)]
    sizes = sorted(offsets, reverse=True)
    report[f"{radius:.4f}"] = {
        "secs": round(time.time() - t0, 2),
        "groups": len(offsets),
        "top": sizes[:15],
        "total_verts": len(flat),
    }
    print(f"RADIUS {radius} GROUPS {len(offsets)} secs {report[f'{radius:.4f}']['secs']} top {sizes[:15]}")
    lib.free_cgroups(groups)

(OUT / "collision_groups_rust.json").write_text(json.dumps(report, ensure_ascii=False, indent=1), encoding="utf-8")
print("DONE")
