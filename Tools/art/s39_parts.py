import bpy, json, os, math, bmesh
import numpy as np
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = r"E:\gameset\Art\TripoAssets\S39\strip"
lab = np.load(os.path.join(OUT, "face_class.npy"))
NAMES = {1:"red",2:"green",3:"yellow",4:"dark",5:"skin",6:"light",7:"mid"}

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=SRC)
src = [o for o in bpy.data.objects if o.type == "MESH"][0]
src.name = "Char"
bpy.context.view_layer.objects.active = src
bpy.ops.object.select_all(action="DESELECT")
src.select_set(True)
bpy.ops.object.duplicate()
base = bpy.context.active_object
base.name = "Char"

made = {}
for cid, nm in NAMES.items():
    o = base.copy(); o.data = base.data.copy(); o.name = "C_" + nm
    bpy.context.collection.objects.link(o)
    bm = bmesh.new(); bm.from_mesh(o.data)
    bm.faces.ensure_lookup_table()
    kill = [f for f in bm.faces if int(lab[f.index]) != cid]
    bmesh.ops.delete(bm, geom=kill, context="FACES")
    bm.to_mesh(o.data); bm.free()
    made[nm] = {"faces": len(o.data.polygons), "verts": len(o.data.vertices)}
    o.hide_render = True
base.hide_render = True

info = {"parts": made}
json.dump(info, open(os.path.join(OUT, "class_parts.json"), "w"), indent=1)

PAL = {"red":(0.92,0.16,0.16),"green":(0.16,0.78,0.28),"yellow":(0.96,0.86,0.12),
       "dark":(0.18,0.18,0.21),"skin":(0.98,0.74,0.62),"light":(0.94,0.94,0.96),"mid":(0.50,0.50,0.56)}
scn = bpy.context.scene
scn.render.engine = "BLENDER_WORKBENCH"
scn.display.shading.light = "STUDIO"
scn.display.shading.color_type = "MATERIAL"
scn.render.resolution_x = 620; scn.render.resolution_y = 760
scn.world = bpy.data.worlds.new("W"); scn.world.use_nodes = True
scn.world.node_tree.nodes["Background"].inputs[0].default_value = (0.09,0.09,0.10,1)
cd = bpy.data.cameras.new("C"); cd.lens = 70
cam = bpy.data.objects.new("C", cd); bpy.context.collection.objects.link(cam); scn.camera = cam
for nm, rgb in PAL.items():
    m = bpy.data.materials.new("M_" + nm); m.use_nodes = True
    b = m.node_tree.nodes.get("Principled BSDF")
    if b: b.inputs["Base Color"].default_value = (*rgb, 1.0)
    ob = bpy.data.objects["C_" + nm]
    ob.data.materials.clear(); ob.data.materials.append(m)

for nm in PAL:
    ob = bpy.data.objects["C_" + nm]
    if len(ob.data.polygons) == 0: continue
    for o in bpy.data.objects:
        if o.type == "MESH": o.hide_render = (o.name != ob.name)
    for tag, ang in [("f",0),("b",180)]:
        a = math.radians(ang); r = 3.0
        cam.location = Vector((math.sin(a)*r, -math.cos(a)*r, 0.30))
        cam.rotation_euler = (Vector((0,0,0.0)) - cam.location).to_track_quat("-Z","Y").to_euler()
        scn.render.filepath = os.path.join(OUT, "cls_%s_%s.png" % (nm, tag))
        bpy.ops.render.render(write_still=True)
print("DSHPARTS " + json.dumps(made, ensure_ascii=False))
