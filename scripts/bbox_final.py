import bpy
from mathutils import Vector
mn = Vector((1e9,)*3); mx = Vector((-1e9,)*3)
n = 0
for o in bpy.data.objects:
    if not o.name.startswith("GEO-") or o.name == "GEO-cyc":
        continue
    n += 1
    for c in o.bound_box:
        w = o.matrix_world @ Vector(c)
        for i in range(3):
            mn[i] = min(mn[i], w[i]); mx[i] = max(mx[i], w[i])
tris = sum(len(o.data.loop_triangles) if o.data.loop_triangles else 0 for o in bpy.data.objects if o.name.startswith("GEO-"))
print("BBOX %.3f x %.3f x %.3f  min_z=%.3f  parts=%d" % (mx[0]-mn[0], mx[1]-mn[1], mx[2]-mn[2], mn[2], n))
