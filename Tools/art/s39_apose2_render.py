"""Render the A-pose source mesh (char_apose_p2) at proper framing so it can be compared
against the reference sheet and the first-version mesh."""
import json
from pathlib import Path

import bpy
import numpy as np
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\apose\char_apose_p2.decoded-96daa02ac7c8.glb"
OUT = Path(r"E:\gameset\Art\TripoAssets\S39\repose")
OUT.mkdir(parents=True, exist_ok=True)
TARGET_H = 1.70

for o in list(bpy.data.objects):
    bpy.data.objects.remove(o, do_unlink=True)
bpy.ops.import_scene.gltf(filepath=SRC)
meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
print("MESHES", [(o.name, len(o.data.vertices)) for o in meshes])
ob = max(meshes, key=lambda o: len(o.data.vertices))
me = ob.data
me.calc_loop_triangles()

co = np.empty(len(me.vertices) * 3, dtype=np.float32)
me.vertices.foreach_get("co", co)
co = co.reshape(-1, 3).astype(np.float64)
lo, hi = co.min(axis=0), co.max(axis=0)
print("RAW_BOUNDS", np.round(lo, 4).tolist(), np.round(hi, 4).tolist(), "TRIS", len(me.polygons))

K = TARGET_H / (hi[2] - lo[2])
ob.scale = (K, K, K)
ob.location = (0.0, 0.0, -lo[2] * K)
bpy.context.view_layer.update()
bpy.context.view_layer.objects.active = ob
bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
bpy.context.view_layer.update()

co = np.empty(len(me.vertices) * 3, dtype=np.float32)
me.vertices.foreach_get("co", co)
co = co.reshape(-1, 3)
print("METRES", np.round(co.min(axis=0), 3).tolist(), np.round(co.max(axis=0), 3).tolist())

# arm angle from vertical, using x-extent at shoulder height
z = co[:, 2]
for h in (1.35, 1.20, 1.00, 0.90):
    band = np.abs(z - h) < 0.02
    if band.sum() > 10:
        print("WIDTH_AT", h, round(float(co[band][:, 0].max() - co[band][:, 0].min()), 3))

scene = bpy.context.scene
scene.render.engine = "BLENDER_WORKBENCH"
scene.display.shading.light = "STUDIO"
scene.display.shading.color_type = "MATERIAL"
scene.display.shading.show_shadows = True
scene.render.resolution_x = 700
scene.render.resolution_y = 980
cam_data = bpy.data.cameras.new("C")
cam_data.type = "ORTHO"
cam_data.ortho_scale = 1.9
cam = bpy.data.objects.new("C", cam_data)
scene.collection.objects.link(cam)
scene.camera = cam
tgt = Vector((0.0, 0.0, 0.88))
for vn, loc in {"f": (0.0, -4.0, 0.88), "side": (-4.0, 0.0, 0.88), "b": (0.0, 4.0, 0.88)}.items():
    cam.location = Vector(loc)
    cam.rotation_euler = (tgt - cam.location).to_track_quat("-Z", "Y").to_euler()
    scene.render.filepath = str(OUT / f"apose2_{vn}.png")
    bpy.ops.render.render(write_still=True)
print("DONE")
