import bpy, json, os, math
import numpy as np
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = r"E:\gameset\Art\TripoAssets\S39\strip\tiles"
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
idx = {r:i for i,r in enumerate(roots)}
cid = np.array([idx[c] for c in comp], dtype=np.int32)
sizes = np.bincount(cid, minlength=len(roots))
order = np.argsort(-sizes)[:36]

col = me.color_attributes.new(name="hl", type="FLOAT_COLOR", domain="POINT")
scn = bpy.context.scene
scn.render.engine = "BLENDER_WORKBENCH"
scn.display.shading.light = "FLAT"
scn.display.shading.color_type = "VERTEX"
scn.render.resolution_x = 380
scn.render.resolution_y = 460
scn.world = bpy.data.worlds.new("W"); scn.world.use_nodes = True
scn.world.node_tree.nodes["Background"].inputs[0].default_value = (0.10,0.10,0.11,1)
cd = bpy.data.cameras.new("C"); cd.lens = 70
cam = bpy.data.objects.new("C", cd); bpy.context.collection.objects.link(cam); scn.camera = cam

GREY = (0.30,0.30,0.33,1.0); RED = (1.0,0.12,0.12,1.0)
views = [("f",0),("b",180)]
for k, r in enumerate(order):
    m = cid == r
    for i in range(n_v):
        col.data[i].color = RED if m[i] else GREY
    for tag, ang in views:
        a = math.radians(ang); rad = 3.0
        cam.location = Vector((math.sin(a)*rad, -math.cos(a)*rad, 0.30))
        cam.rotation_euler = (Vector((0,0,0.0)) - cam.location).to_track_quat("-Z","Y").to_euler()
        scn.render.filepath = os.path.join(OUT, "t%02d_%s.png" % (k, tag))
        bpy.ops.render.render(write_still=True)
print("DSHTILES done " + json.dumps({"tiles": len(order)}))
