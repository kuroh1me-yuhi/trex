"""Targeted peel test: find the islands that make up the FRONT CHEST coat patch, delete only
those, and see whether a body surface remains underneath (correct framing, real metres).

If the coat is its own island(s) -> stripping is possible.
If deleting it exposes a hollow interior -> the model is a single fused surface and must be
reposed rather than peeled.
"""
import json
from pathlib import Path

import bmesh
import bpy
import numpy as np
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = Path(r"E:\gameset\Art\TripoAssets\S39\strip\proof2")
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
fcen = np.empty(len(me.polygons) * 3, dtype=np.float32)
me.polygons.foreach_get("center", fcen)
FC = fcen.reshape(-1, 3)
print("BOUNDS", np.round(co.min(axis=0), 3).tolist(), np.round(co.max(axis=0), 3).tolist())

cx = float(np.median(co[(co[:, 2] > 1.0) & (co[:, 2] < 1.35)][:, 0]))
zz, yy = FC[:, 2], FC[:, 1]
rr = np.hypot(FC[:, 0] - cx, FC[:, 1])
front_chest = (zz > 1.00) & (zz < 1.32) & (rr < 0.22) & (yy < -0.04)
print("FRONT_CHEST_FACES", int(front_chest.sum()), "CX", round(cx, 3))

# ---- islands ----
bm = bmesh.new()
bm.from_mesh(me)
bm.faces.ensure_lookup_table()
fidx = np.full(len(bm.faces), -1, dtype=np.int32)
isl = 0
for f in bm.faces:
    if fidx[f.index] >= 0:
        continue
    stack = [f]
    fidx[f.index] = isl
    while stack:
        cur = stack.pop()
        for e in cur.edges:
            for nf in e.link_faces:
                if fidx[nf.index] < 0:
                    fidx[nf.index] = isl
                    stack.append(nf)
    isl += 1
print("ISLANDS", isl)
bm.free()

rows = []
for i in range(isl):
    m = fidx == i
    n = int(m.sum())
    if n < 200:
        continue
    hit = int((m & front_chest).sum())
    rows.append((i, n, hit, round(hit / n, 3) if n else 0.0))
rows.sort(key=lambda r: (-r[2], -r[1]))
print("TOP_ISLANDS_BY_FRONT_CHEST", json.dumps(rows[:12]))

cands = [r[0] for r in rows[:4] if r[2] > 500]
print("CAND_ISLANDS", cands)
(OUT / "island_front_chest.json").write_text(json.dumps({"islands": isl, "rows": rows[:40],
                                                         "cands": cands}, indent=1), encoding="utf-8")

scene = bpy.context.scene
scene.render.engine = "BLENDER_WORKBENCH"
scene.display.shading.light = "STUDIO"
scene.display.shading.color_type = "MATERIAL"
scene.display.shading.show_shadows = True
scene.render.resolution_x = 760
scene.render.resolution_y = 980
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


shoot("before", (cx, 0, 1.16), 0.75, {"f": (cx, -2.0, 1.16), "q34": (cx - 1.3, -1.5, 1.3)})

bm = bmesh.new()
bm.from_mesh(me)
bm.faces.ensure_lookup_table()
kill = [bm.faces[i] for i in np.nonzero(np.isin(fidx, cands))[0]]
print("KILLING", len(kill))
bmesh.ops.delete(bm, geom=kill, context="FACES_ONLY")
bm.to_mesh(me)
bm.free()
me.update()

shoot("after", (cx, 0, 1.16), 0.75, {"f": (cx, -2.0, 1.16), "q34": (cx - 1.3, -1.5, 1.3)})
shoot("after_full", (0, 0, 0.88), 1.85, {"f": (0, -4.0, 0.88)})
print("DONE")
