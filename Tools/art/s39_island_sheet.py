import bpy, json, os, math
import numpy as np
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = r"E:\gameset\Art\TripoAssets\S39\strip\isl_sheet"
os.makedirs(OUT, exist_ok=True)

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=SRC)
ob = [o for o in bpy.data.objects if o.type == "MESH"][0]
me = ob.data
n_v = len(me.vertices)
parent = list(range(n_v))
def find(a):
    while parent[a] != a:
        parent[a] = parent[parent[a]]; a = parent[a]
    return a
for e in me.edges:
    ra, rb = find(e.vertices[0]), find(e.vertices[1])
    if ra != rb: parent[rb] = ra
comp = [find(i) for i in range(n_v)]
roots = sorted(set(comp))
sizes = {r: comp.count(r) for r in roots}
top = sorted(roots, key=lambda r: -sizes[r])[:30]

col = me.color_attributes.new(name="hl", type="FLOAT_COLOR", domain="POINT")
scn = bpy.context.scene
scn.render.engine = "BLENDER_WORKBENCH"
scn.display.shading.light = "FLAT"
scn.display.shading.color_type = "VERTEX"
scn.render.resolution_x = 420
scn.render.resolution_y = 520
scn.world = bpy.data.worlds.new("W"); scn.world.use_nodes = True
scn.world.node_tree.nodes["Background"].inputs[0].default_value = (0.10,0.10,0.11,1)
cam_data = bpy.data.cameras.new("C"); cam_data.lens = 70
cam = bpy.data.objects.new("C", cam_data); bpy.context.collection.objects.link(cam); scn.camera = cam

sel = set()
for k, r in enumerate(top):
    sel.add(r)
    for i in range(n_v):
        on = comp[i] in sel
        col.data[i].color = (0.95,0.16,0.16,1) if on else (0.34,0.34,0.36,1)
    for tag, ang in [("f",0),("b",180)]:
        a = math.radians(ang); rad = 3.2
        cam.location = Vector((math.sin(a)*rad, -math.cos(a)*rad, 0.75))
        cam.rotation_euler = (Vector((0,0,0)) - cam.location).to_track_quat("-Z","Y").to_euler()
        scn.render.filepath = os.path.join(OUT, "i%02d_%s.png" % (k, tag))
        bpy.ops.render.render(write_still=True)

json.dump([{"k": k, "verts": sizes[r]} for k, r in enumerate(top)],
          open(os.path.join(OUT, "order.json"), "w"), indent=1)
print("DSHSHEET done " + str(len(top)))
