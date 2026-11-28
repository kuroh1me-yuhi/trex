"""Identify what the big islands actually are: render each candidate island highlighted
(red) against the rest (grey), front + side, then build a contact sheet."""
import json
import subprocess
from pathlib import Path

import bmesh
import bpy
import numpy as np
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = Path(r"E:\gameset\Art\TripoAssets\S39\strip\proof2\isl")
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
bpy.context.view_layer.objects.active = ob
bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
bpy.context.view_layer.update()

co = np.empty(len(me.vertices) * 3, dtype=np.float32)
me.vertices.foreach_get("co", co)
co = co.reshape(-1, 3)
nvert = len(me.vertices)
nloop = len(me.loops)
nface = len(me.polygons)

# vertex-based islands
bm = bmesh.new()
bm.from_mesh(me)
bm.verts.ensure_lookup_table()
vidx = np.full(nvert, -1, dtype=np.int32)
isl = 0
for v in bm.verts:
    if vidx[v.index] >= 0:
        continue
    stack = [v]
    vidx[v.index] = isl
    while stack:
        cur = stack.pop()
        for e in cur.link_edges:
            ov = e.other_vert(cur)
            if vidx[ov.index] < 0:
                vidx[ov.index] = isl
                stack.append(ov)
    isl += 1
print("VERT_ISLANDS", isl)

fv_any = None
bm.free()

# face -> island via first loop vertex
loop_vert = np.empty(nloop, dtype=np.int32)
me.loops.foreach_get("vertex_index", loop_vert)
loop_total = np.empty(nface, dtype=np.int32)
me.polygons.foreach_get("loop_total", loop_total)
loop_start = np.empty(nface, dtype=np.int32)
me.polygons.foreach_get("loop_start", loop_start)
face_isl = vidx[loop_vert[loop_start]]

fcen = np.empty(nface * 3, dtype=np.float32)
me.polygons.foreach_get("center", fcen)
FC = fcen.reshape(nface, 3)

sizes = np.bincount(face_isl, minlength=isl)
order = np.argsort(sizes)[::-1][:14]
print("TOP", [(int(i), int(sizes[i])) for i in order])

# describe each island
rows = []
for i in order:
    m = face_isl == i
    c = FC[m].mean(axis=0)
    lo_i, hi_i = FC[m].min(axis=0), FC[m].max(axis=0)
    rows.append({"isl": int(i), "faces": int(sizes[i]),
                 "ctr": [round(float(v), 3) for v in c],
                 "dim": [round(float(v), 3) for v in (hi_i - lo_i)]})
    print("ISL", int(i), int(sizes[i]), "ctr", np.round(c, 3).tolist(), "dim", np.round(hi_i - lo_i, 3).tolist())
(OUT / "islands_describe.json").write_text(json.dumps(rows, indent=1), encoding="utf-8")

# render
scene = bpy.context.scene
scene.render.engine = "BLENDER_WORKBENCH"
scene.display.shading.light = "STUDIO"
scene.display.shading.color_type = "VERTEX"
scene.display.shading.show_shadows = False
scene.render.resolution_x = 520
scene.render.resolution_y = 700
cam_data = bpy.data.cameras.new("C")
cam_data.type = "ORTHO"
cam_data.ortho_scale = 1.95
cam = bpy.data.objects.new("C", cam_data)
scene.collection.objects.link(cam)
scene.camera = cam
tgt = Vector((0.0, 0.0, 0.88))

attr = me.color_attributes.new(name="Isl", type="FLOAT_COLOR", domain="POINT")
me.color_attributes.active_color = attr

RED = np.array([0.95, 0.10, 0.10, 1.0], dtype=np.float32)
GREY = np.array([0.62, 0.62, 0.62, 1.0], dtype=np.float32)

for i in order:
    vmask = vidx == i
    rgba = np.where(vmask[:, None], RED, GREY).astype(np.float32)
    attr.data.foreach_set("color", rgba.reshape(-1))
    for vn, loc in {"f": (0.0, -4.0, 0.88), "s": (-4.0, 0.0, 0.88)}.items():
        cam.location = Vector(loc)
        cam.rotation_euler = (tgt - cam.location).to_track_quat("-Z", "Y").to_euler()
        scene.render.filepath = str(OUT / f"i{int(i):03d}_{vn}.png")
        bpy.ops.render.render(write_still=True)
    print("SHOT", int(i))
print("DONE")
