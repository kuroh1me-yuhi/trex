"""Airtight check: is the first-version mesh a single fused watertight shell?"""
import bmesh
import bpy
import numpy as np
from pathlib import Path

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o, do_unlink=True)
bpy.ops.import_scene.gltf(filepath=SRC)
ob = max([o for o in bpy.context.scene.objects if o.type == "MESH"], key=lambda o: len(o.data.vertices))
me = ob.data

bm = bmesh.new()
bm.from_mesh(me)
boundary = sum(1 for e in bm.edges if len(e.link_faces) == 1)
nonmanifold = sum(1 for e in bm.edges if len(e.link_faces) > 2)
print("EDGES", len(bm.edges), "BOUNDARY", boundary, "NONMANIFOLD", nonmanifold)

seen = set()
islands = 0
for f in bm.faces:
    if f.index in seen:
        continue
    islands += 1
    stack = [f]
    seen.add(f.index)
    while stack:
        cur = stack.pop()
        for e in cur.edges:
            for nf in e.link_faces:
                if nf.index not in seen:
                    seen.add(nf.index)
                    stack.append(nf)
print("ISLANDS_BY_EDGE", islands)
bm.free()

# winding consistency: a closed shell has every edge with exactly 2 faces sharing it in
# opposite directions. Report reversed-face count.
bm = bmesh.new()
bm.from_mesh(me)
bad = 0
for e in bm.edges:
    if len(e.link_faces) != 2:
        continue
    f1, f2 = e.link_faces
    l1 = next((l for l in f1.loops if l.edge == e), None)
    l2 = next((l for l in f2.loops if l.edge == e), None)
    if l1 and l2 and l1.vert == l2.vert:
        bad += 1
print("SAME_DIRECTION_EDGES", bad, "of", len(bm.edges))
bm.free()
print("DONE")
