"""Decisive test: does the first-version Tripo mesh have an inner body surface under the coat?

A 'peel the coat' workflow only makes sense if the torso has ≥2 nested surface rings
(outer garment + inner body). A Tripo output is usually one fused shell, so peeling
would leave a hole. This script measures nested rings per horizontal slice and renders
a correctly scaled proof image.
"""
import json
from pathlib import Path

import bpy
import numpy as np
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = Path(r"E:\gameset\Art\TripoAssets\S39\strip\sem")
TARGET_H = 1.70

for ob in list(bpy.data.objects):
    bpy.data.objects.remove(ob, do_unlink=True)
bpy.ops.import_scene.gltf(filepath=SRC)
ob = max([o for o in bpy.context.scene.objects if o.type == "MESH"], key=lambda o: len(o.data.vertices))
me = ob.data
me.calc_loop_triangles()
nface, nloop, nvert = len(me.polygons), len(me.loops), len(me.vertices)

world = np.empty(nvert * 3, dtype=np.float32)
me.vertices.foreach_get("co", world)
world = world.reshape(nvert, 3).astype(np.float64)
lo, hi = world.min(axis=0), world.max(axis=0)
K = TARGET_H / (hi[2] - lo[2])
print("K", round(K, 6), "RAW_SPAN", np.round(hi - lo, 4).tolist())

# scale the object so metres are real, then re-read
ob.scale = (K, K, K)
bpy.context.view_layer.update()
ME_V = world * K
ME_V[:, 2] -= lo[2] * K
print("METRE_BOUNDS", np.round(ME_V.min(axis=0), 3).tolist(), np.round(ME_V.max(axis=0), 3).tolist())

# ---------- nested-ring analysis per slice ----------
zs = [0.95, 1.02, 1.08, 1.15, 1.22, 1.30]
report = {}
for zc in zs:
    band = np.abs(ME_V[:, 2] - zc) < 0.01
    pts = ME_V[band]
    if len(pts) < 50:
        report[f"{zc:.2f}"] = {"verts": int(len(pts)), "note": "too few"}
        continue
    # radial profile around the torso axis (x≈0, y≈0)
    rr = np.hypot(pts[:, 0], pts[:, 1])
    hist, edges = np.histogram(rr, bins=40, range=(0.0, 0.60))
    # count peaks = number of nested surfaces along the radius
    peaks = [i for i in range(1, len(hist) - 1)
             if hist[i] >= 12 and hist[i] >= hist[i - 1] and hist[i] >= hist[i + 1]]
    report[f"{zc:.2f}"] = {
        "verts": int(len(pts)),
        "r_min": round(float(rr.min()), 3),
        "r_max": round(float(rr.max()), 3),
        "peak_bins": [round(float(edges[p]), 3) for p in peaks],
        "hist": hist.tolist(),
    }
    print("SLICE", zc, "verts", len(pts), "r", round(float(rr.min()), 3), round(float(rr.max()), 3),
          "peaks", [round(float(edges[p]), 3) for p in peaks])

(OUT / "ring_analysis.json").write_text(json.dumps(report, ensure_ascii=False, indent=1), encoding="utf-8")

# ---------- correctly-framed render ----------
scene = bpy.context.scene
scene.render.engine = "BLENDER_WORKBENCH"
scene.display.shading.light = "STUDIO"
scene.display.shading.color_type = "MATERIAL"
scene.display.shading.show_shadows = True
scene.render.resolution_x = 700
scene.render.resolution_y = 900
cam_data = bpy.data.cameras.new("C")
cam_data.type = "ORTHO"
cam_data.ortho_scale = 1.95
cam = bpy.data.objects.new("C", cam_data)
scene.collection.objects.link(cam)
scene.camera = cam
target = Vector((0.0, 0.0, 0.88))
for vn, loc in (("f", (0.0, -4.0, 0.88)), ("q34", (-2.6, -3.0, 1.1))):
    cam.location = Vector(loc)
    cam.rotation_euler = (target - cam.location).to_track_quat("-Z", "Y").to_euler()
    scene.render.filepath = str(OUT / f"scaled_{vn}.png")
    bpy.ops.render.render(write_still=True)
print("DONE")
