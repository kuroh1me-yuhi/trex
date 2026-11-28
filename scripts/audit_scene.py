# Compact structural audit of the machine collection.
import bpy, bmesh

tot_v = tot_f = 0
bad_manifold = []
ngons = 0
loose = 0
nomat = []
mats = {}
obs = [o for o in bpy.data.objects if o.name.startswith("GEO-") and o.type == 'MESH']
for ob in obs:
    me = ob.data
    bm = bmesh.new()
    bm.from_mesh(me)
    non = sum(1 for e in bm.edges if not e.is_manifold and len(e.link_faces) > 1)
    bnd = sum(1 for e in bm.edges if len(e.link_faces) == 1)
    lv = sum(1 for v in bm.verts if not v.link_edges)
    ng = sum(1 for f in bm.faces if len(f.verts) > 4)
    tot_v += len(bm.verts)
    tot_f += len(bm.faces)
    ngons += ng
    loose += lv
    if non or bnd or lv:
        bad_manifold.append((ob.name, non, bnd, lv, ng))
    bm.free()
    if not ob.data.materials:
        nomat.append(ob.name)
    for m in ob.data.materials:
        mats[m.name] = mats.get(m.name, 0) + 1

print(f"AUDIT objects={len(obs)} verts={tot_v} faces={tot_f} ngons={ngons} loose={loose}")
print("AUDIT non_manifold_open_objects:", len(bad_manifold))
for b in bad_manifold[:12]:
    print("   ", b)
print("AUDIT materials:", {k: v for k, v in sorted(mats.items())})
print("AUDIT objects_without_material:", nomat)
zs = []
for ob in obs:
    for v in ob.data.vertices:
        zs.append((ob.matrix_world @ v.co).z)
print(f"AUDIT height_min={min(zs):.3f} height_max={max(zs):.3f}")
xs = [(ob.matrix_world @ v.co).x for ob in obs for v in ob.data.vertices]
ys = [(ob.matrix_world @ v.co).y for ob in obs for v in ob.data.vertices]
print(f"AUDIT width_x={max(xs)-min(xs):.3f} depth_y={max(ys)-min(ys):.3f}")
