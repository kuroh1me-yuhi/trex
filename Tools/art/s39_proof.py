"""Final proof: cut a chest window on the first-version mesh, frame correctly, look inside.

Framing notes: the raw mesh is ~0.98 units tall; we apply real metres (1.70 m) to the
object so the camera and the numbers agree.
"""
import json
import math
from pathlib import Path

import bmesh
import bpy
import numpy as np
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = Path(r"E:\gameset\Art\TripoAssets\S39\strip\proof")
OUT.mkdir(parents=True, exist_ok=True)
TARGET_H = 1.70

for o in list(bpy.data.objects):
    bpy.data.objects.remove(o, do_unlink=True)
bpy.ops.import_scene.gltf(filepath=SRC)
ob = max([o for o in bpy.context.scene.objects if o.type == "MESH"], key=lambda o: len(o.data.vertices))
me = ob.data
me.calc_loop_triangles()

co = np.empty(len(me.vertices) * 3, dtype=np.float32)
me.vertices.foreach_get("co", co)
co = co.reshape(-1, 3).astype(np.float64)
lo, hi = co.min(axis=0), co.max(axis=0)
K = TARGET_H / (hi[2] - lo[2])

ob.scale = (K, K, K)
ob.location = (0.0, 0.0, -lo[2] * K)
bpy.context.view_layer.update()
deps = bpy.context.evaluated_depsgraph_get()
bpy.context.view_layer.objects.active = ob
bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
bpy.context.view_layer.update()

co = np.empty(len(me.vertices) * 3, dtype=np.float32)
me.vertices.foreach_get("co", co)
co = co.reshape(-1, 3)
print("APPLIED_BOUNDS", np.round(co.min(axis=0), 3).tolist(), np.round(co.max(axis=0), 3).tolist())

cx = float(np.median(co[(co[:, 2] > 1.0) & (co[:, 2] < 1.35)][:, 0]))
print("CX", round(cx, 3))

fcen = np.empty(len(me.polygons) * 3, dtype=np.float32)
me.polygons.foreach_get("center", fcen)
FC = fcen.reshape(-1, 3)

scene = bpy.context.scene
scene.render.engine = "BLENDER_WORKBENCH"
scene.display.shading.light = "STUDIO"
scene.display.shading.color_type = "MATERIAL"
scene.display.shading.show_shadows = True
scene.render.resolution_x = 760
scene.render.resolution_y = 980
scene.world = scene.world or bpy.data.worlds.new("W")
cam_data = bpy.data.cameras.new("C")
cam_data.type = "ORTHO"
cam = bpy.data.objects.new("C", cam_data)
scene.collection.objects.link(cam)
scene.camera = cam


def shoot(tag, target, scale, locs):
    cam_data.ortho_scale = scale
    for vn, loc in locs.items():
        cam.location = Vector(loc)
        cam.rotation_euler = (Vector(target) - cam.location).to_track_quat("-Z", "Y").to_euler()
        scene.render.filepath = str(OUT / f"{tag}_{vn}.png")
        bpy.ops.render.render(write_still=True)
    print("SHOT", tag)


# 1) whole body, correct framing
shoot("full", (0, 0, 0.88), 1.85, {
    "f": (0.0, -4.0, 0.88),
    "q34": (-2.6, -3.0, 1.25),
    "side": (-4.0, 0.0, 0.88),
})

# 2) chest close-up before cutting
shoot("chest_before", (cx, 0, 1.18), 0.62, {
    "f": (cx, -2.0, 1.18),
    "q34": (cx - 1.4, -1.6, 1.32),
})

# 3) cut a chest window and look inside
zz, rr = FC[:, 2], np.hypot(FC[:, 0] - cx, FC[:, 1])
window = (zz > 1.02) & (zz < 1.30) & (rr < 0.19) & (FC[:, 1] < -0.02)
print("WINDOW_FACES", int(window.sum()))

bm = bmesh.new()
bm.from_mesh(me)
bm.faces.ensure_lookup_table()
bmesh.ops.delete(bm, geom=[bm.faces[i] for i in np.nonzero(window)[0]], context="FACES_ONLY")
bm.to_mesh(me)
bm.free()
me.update()

shoot("chest_after", (cx, 0, 1.18), 0.62, {
    "f": (cx, -2.0, 1.18),
    "q34": (cx - 1.4, -1.6, 1.32),
})
shoot("full_after", (0, 0, 0.88), 1.85, {"f": (0.0, -4.0, 0.88)})

# how much of the cut boundary is open (non-manifold edges) — proves single shell
nonmanifold = sum(1 for e in me.edges if len([p for p in e.link_faces]) if False) if False else None
bm2 = bmesh.new()
bm2.from_mesh(me)
boundary = sum(1 for e in bm2.edges if len(e.link_faces) == 1)
print("BOUNDARY_EDGES_AFTER_CUT", boundary)
bm2.free()
print("DONE")
