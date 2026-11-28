"""Decisive peel test: delete the presumed garment faces on the torso and look inside.

If an inner body surface exists, the cut region shows skin. If the model is one fused
shell (typical Tripo output), the cut exposes a hollow interior -> peeling is impossible.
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
MV = world * K
MV[:, 2] -= lo[2] * K

fcen = np.empty(nface * 3, dtype=np.float32)
me.polygons.foreach_get("center", fcen)
FC = fcen.reshape(nface, 3).astype(np.float64) * K
FC[:, 2] -= lo[2] * K

# torso box: chest/belly cylinder around the vertical axis, excluding arms (|x| small)
cx = float(np.median(MV[(MV[:, 2] > 1.0) & (MV[:, 2] < 1.35)][:, 0]))
print("TORSO_CX", round(cx, 3))
zz = FC[:, 2]
rr = np.hypot(FC[:, 0] - cx, FC[:, 1])
torso_shell = (zz > 1.00) & (zz < 1.32) & (rr < 0.24)
print("TORSO_SHELL_FACES", int(torso_shell.sum()))

# ray test: from the torso axis outward, count surface crossings per direction
import mathutils

bvh = mathutils.bvhtree.BVHTree.FromPolygons(
    [tuple(v) for v in MV], [tuple(p.vertices) for p in me.polygons], all_triangles=True
)
hits_report = {}
origin_z = [1.05, 1.12, 1.20, 1.28]
for z0 in origin_z:
    row = {}
    for ang in range(0, 360, 30):
        d = mathutils.Vector((np.cos(np.radians(ang)), np.sin(np.radians(ang)), 0.0))
        o = mathutils.Vector((cx, 0.0, z0))
        crossings = 0
        dist = 0.0
        while dist < 0.55:
            hit = bvh.ray_cast(o + d * dist, d)
            if hit[0] is None:
                break
            crossings += 1
            dist = (hit[0] - o).length + 0.0005
        row[str(ang)] = crossings
    hits_report[f"{z0:.2f}"] = row
    print("RAY", z0, json.dumps(row))
(OUT / "ray_crossings.json").write_text(json.dumps(hits_report, indent=1), encoding="utf-8")

# render: with and without the torso shell
scene = bpy.context.scene
scene.render.engine = "BLENDER_WORKBENCH"
scene.display.shading.light = "STUDIO"
scene.display.shading.color_type = "MATERIAL"
scene.display.shading.show_backface_culling = False
scene.render.resolution_x = 700
scene.render.resolution_y = 900
cam_data = bpy.data.cameras.new("C")
cam_data.type = "ORTHO"
cam_data.ortho_scale = 1.95
cam = bpy.data.objects.new("C", cam_data)
scene.collection.objects.link(cam)
scene.camera = cam
target = Vector((cx, 0.0, 0.88))


def shoot(tag, locs=(("f", (cx, -4.0, 0.88)), ("q34", (cx - 2.6, -3.0, 1.1)))):
    for vn, loc in locs:
        cam.location = Vector(loc)
        cam.rotation_euler = (target - cam.location).to_track_quat("-Z", "Y").to_euler()
        scene.render.filepath = str(OUT / f"peel_{tag}_{vn}.png")
        bpy.ops.render.render(write_still=True)
    print("SHOT", tag)


shoot("before")

import bmesh

bm = bmesh.new()
bm.from_mesh(me)
bm.faces.ensure_lookup_table()
kill = [bm.faces[i] for i in np.nonzero(torso_shell)[0]]
# delete faces but keep the surrounding geometry (no vertex deletion)
bmesh.ops.delete(bm, geom=kill, context="FACES_ONLY")
bm.to_mesh(me)
bm.free()
me.update()
print("DELETED", len(kill))
shoot("after")
print("DONE")
