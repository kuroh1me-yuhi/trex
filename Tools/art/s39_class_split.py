import bpy, json, os, math
import numpy as np
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = r"E:\gameset\Art\TripoAssets\S39\strip"
lab = np.load(os.path.join(OUT, "face_class.npy"))
NAMES = {1:"red",2:"green",3:"yellow",4:"dark",5:"skin",6:"light",7:"mid"}

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=SRC)
ob = [o for o in bpy.data.objects if o.type == "MESH"][0]
me = ob.data
bpy.context.view_layer.objects.active = ob

# select faces of one class at a time via bmesh
import bmesh
results = {}
for cid, nm in NAMES.items():
    bm = bmesh.from_edit_mesh(me) if me.is_editmode else None
    bpy.ops.object.mode_set(mode="OBJECT")
    for p in me.polygons:
        p.select = False
    mask = lab == cid
    sel = np.nonzero(mask)[0]
    for i in sel:
        me.polygons[int(i)].select = True
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_mode(type="FACE")
    bpy.ops.object.mode_set(mode="OBJECT")
    before = set(o.name for o in bpy.data.objects)
    bpy.ops.object.mode_set(mode="EDIT")
    try:
        bpy.ops.mesh.separate(type="SELECTED")
    except Exception as e:
        results[nm] = {"err": str(e)}
        bpy.ops.object.mode_set(mode="OBJECT"); continue
    bpy.ops.object.mode_set(mode="OBJECT")
    after = set(o.name for o in bpy.data.objects)
    new = sorted(after - before)
    for n in new:
        o2 = bpy.data.objects[n]
        o2.name = "C_%s" % nm
    results[nm] = {"faces": int(mask.sum()), "new_objects": len(new)}

bpy.ops.object.mode_set(mode="OBJECT")
parts = [o for o in bpy.data.objects if o.type == "MESH"]
info = []
for o in parts:
    info.append({"name": o.name, "verts": len(o.data.vertices), "polys": len(o.data.polygons)})
info.sort(key=lambda d: -d["polys"])
json.dump({"sep": results, "parts": info}, open(os.path.join(OUT,"class_split.json"),"w"), indent=1)

# render each class object alone
PALETTE = {"C_red":(0.92,0.16,0.16),"C_green":(0.16,0.78,0.28),"C_yellow":(0.96,0.86,0.12),
           "C_dark":(0.16,0.16,0.19),"C_skin":(0.98,0.74,0.62),"C_light":(0.94,0.94,0.96),
           "C_mid":(0.50,0.50,0.56),"Char":(0.60,0.60,0.62)}
scn = bpy.context.scene
scn.render.engine = "BLENDER_WORKBENCH"
scn.display.shading.light = "STUDIO"
scn.display.shading.color_type = "MATERIAL"
scn.render.resolution_x = 620
scn.render.resolution_y = 760
scn.world = bpy.data.worlds.new("W"); scn.world.use_nodes = True
scn.world.node_tree.nodes["Background"].inputs[0].default_value = (0.09,0.09,0.10,1)
cd = bpy.data.cameras.new("C"); cd.lens = 70
cam = bpy.data.objects.new("C", cd); bpy.context.collection.objects.link(cam); scn.camera = cam
for nm, rgb in PALETTE.items():
    if nm not in bpy.data.objects: continue
    m = bpy.data.materials.get("M_"+nm) or bpy.data.materials.new("M_"+nm)
    m.use_nodes = True
    b = m.node_tree.nodes.get("Principled BSDF")
    if b: b.inputs["Base Color"].default_value = (*rgb, 1.0)
    o = bpy.data.objects[nm]
    o.data.materials.clear(); o.data.materials.append(m)

for nm in [k for k in PALETTE if k in bpy.data.objects]:
    for o in bpy.data.objects:
        if o.type == "MESH": o.hide_render = (o.name != nm)
    for tag, ang in [("f",0),("b",180)]:
        a = math.radians(ang); r = 3.0
        cam.location = Vector((math.sin(a)*r, -math.cos(a)*r, 0.30))
        cam.rotation_euler = (Vector((0,0,0.0)) - cam.location).to_track_quat("-Z","Y").to_euler()
        scn.render.filepath = os.path.join(OUT, "part_%s_%s.png" % (nm, tag))
        bpy.ops.render.render(write_still=True)
print("DSHSPLIT " + json.dumps({"sep": results, "nparts": len(info)}, ensure_ascii=False))
