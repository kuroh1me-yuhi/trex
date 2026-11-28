"""S39g step 3: render the dynamic-pose high-poly with a known orthographic mapping.

Writes meta JSON so the overlay step can convert world (metre) coordinates to pixels.
Projection: ortho, 900x1200 px, ortho_scale = S (height in world units spans 1200 px).
front view  = camera at -Y, screen right = +X, screen up = +Z
side  view  = camera at +X, screen right = +Y, screen up = +Z
"""

import json
import os

import bpy
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\hifi\char_hifi_raw.decoded-ca3b5976d85c.glb"
OUT = r"E:\gameset\Art\TripoAssets\S39\final\renders"
META = r"E:\gameset\Art\TripoAssets\S39\final\grid_meta.json"

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=SRC)
meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
lo = Vector((1e9, 1e9, 1e9))
hi = Vector((-1e9, -1e9, -1e9))
for obj in meshes:
    for v in obj.data.vertices:
        p = obj.matrix_world @ v.co
        for i in range(3):
            lo[i] = min(lo[i], p[i])
            hi[i] = max(hi[i], p[i])
centre = (lo + hi) * 0.5
S = (hi.z - lo.z) * 1.06  # ortho scale: full height + margin

scene = bpy.context.scene
scene.render.engine = "BLENDER_EEVEE_NEXT"
scene.render.resolution_x = 900
scene.render.resolution_y = 1200
scene.render.image_settings.file_format = "PNG"
scene.view_settings.look = "AgX - Medium High Contrast"
scene.eevee.taa_render_samples = 16
world = bpy.data.worlds.new("W")
world.use_nodes = True
world.node_tree.nodes["Background"].inputs["Color"].default_value = (1, 1, 1, 1)
scene.world = world
cam_data = bpy.data.cameras.new("Cam")
cam_data.type = "ORTHO"
cam_data.ortho_scale = S
cam = bpy.data.objects.new("Cam", cam_data)
scene.collection.objects.link(cam)
scene.camera = cam
lamp_data = bpy.data.lights.new("Sun", "SUN")
lamp_data.energy = 3.0
lamp = bpy.data.objects.new("Sun", lamp_data)
scene.collection.objects.link(lamp)
lamp.rotation_euler = (0.6, 0.0, 0.5)

views = {"front": (0.0, -1.0, 0.0), "side": (1.0, 0.0, 0.0)}
meta = {"S": S, "centre": list(centre), "size_px": [900, 1200], "views": {}}
for name, offset in views.items():
    cam.location = centre + Vector(offset) * 3.0
    cam.rotation_euler = (centre - cam.location).to_track_quat("-Z", "Y").to_euler()
    out = os.path.join(OUT, "grid_raw_%s.png" % name)
    scene.render.filepath = out
    bpy.ops.render.render(write_still=True)
    meta["views"][name] = out
meta["bounds_lo"] = list(lo)
meta["bounds_hi"] = list(hi)
with open(META, "w", encoding="utf-8") as fh:
    json.dump(meta, fh, indent=2)
print("[S39G-03] done S=%.4f centre=%s" % (S, tuple(round(c, 4) for c in centre)), flush=True)
