import bpy, json, os, math
import numpy as np
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = r"E:\gameset\Art\TripoAssets\S39\strip"
lab = np.load(os.path.join(OUT, "face_class.npy"))

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=SRC)
ob = [o for o in bpy.data.objects if o.type == "MESH"][0]
me = ob.data
PAL = {1:(0.90,0.15,0.15),2:(0.15,0.75,0.25),3:(0.95,0.85,0.10),4:(0.12,0.12,0.14),
       5:(0.95,0.72,0.60),6:(0.92,0.92,0.95),7:(0.45,0.45,0.50)}
vlab = np.full(len(me.vertices), 7, dtype=np.int32)
votes = {}
for poly in me.polygons:
    l = int(lab[poly.index])
    for vi in poly.vertices:
        votes.setdefault(vi, {})
        votes[vi][l] = votes[vi].get(l, 0) + 1
for vi, d in votes.items():
    vlab[vi] = max(d.items(), key=lambda kv: kv[1])[0]

col = me.color_attributes.new(name="cls", type="FLOAT_COLOR", domain="POINT")
for i in range(len(me.vertices)):
    c = PAL[int(vlab[i])]
    col.data[i].color = (c[0], c[1], c[2], 1.0)

scn = bpy.context.scene
scn.render.engine = "BLENDER_WORKBENCH"
scn.display.shading.light = "FLAT"
scn.display.shading.color_type = "VERTEX"
scn.render.resolution_x = 820
scn.render.resolution_y = 1000
scn.world = bpy.data.worlds.new("W"); scn.world.use_nodes = True
scn.world.node_tree.nodes["Background"].inputs[0].default_value = (0.10,0.10,0.11,1)
cd = bpy.data.cameras.new("C"); cd.lens = 70
cam = bpy.data.objects.new("C", cd); bpy.context.collection.objects.link(cam); scn.camera = cam
for tag, ang in [("front",0),("back",180),("left",90)]:
    a = math.radians(ang); r = 3.2
    cam.location = Vector((math.sin(a)*r, -math.cos(a)*r, 0.35))
    cam.rotation_euler = (Vector((0,0,0.02)) - cam.location).to_track_quat("-Z","Y").to_euler()
    scn.render.filepath = os.path.join(OUT, "cls_%s.png" % tag)
    bpy.ops.render.render(write_still=True)
print("DSHCLS_VIEWS ok")
