import bpy, json, os, math, colorsys
import numpy as np
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\char_pbr.decoded-1477288c760f.glb"
OUT = r"E:\gameset\Art\TripoAssets\S39\strip"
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
top = sorted(roots, key=lambda r: -sizes[r])[:48]

palette = {}
for k, r in enumerate(top):
    h = (k * 0.61803398875) % 1.0
    s = 0.85 if k % 2 == 0 else 0.55
    v = 1.0 if k % 3 else 0.75
    palette[r] = colorsys.hsv_to_rgb(h, s, v)
GREY = (0.30, 0.30, 0.32)
idof = {r: k for k, r in enumerate(top)}

col = me.color_attributes.new(name="island", type="FLOAT_COLOR", domain="POINT")
data = col.data
for i in range(n_v):
    c = palette.get(comp[i], GREY)
    data[i].color = (c[0], c[1], c[2], 1.0)

me.color_attributes.active_color = col
scn = bpy.context.scene
scn.render.engine = "BLENDER_WORKBENCH"
sh = scn.display.shading
sh.light = "FLAT"
sh.color_type = "VERTEX"
sh.show_object_outline = False
scn.render.resolution_x = 900
scn.render.resolution_y = 1100
scn.render.film_transparent = False
scn.world = bpy.data.worlds.new("W")
scn.world.use_nodes = True
scn.world.node_tree.nodes["Background"].inputs[0].default_value = (0.12,0.12,0.13,1)

cam_data = bpy.data.cameras.new("C"); cam_data.lens = 70
cam = bpy.data.objects.new("C", cam_data); bpy.context.collection.objects.link(cam); scn.camera = cam
center = Vector((0,0,0.0))
for tag, ang in [("front",0),("left",90),("back",180),("q34",35)]:
    a = math.radians(ang); r = 3.2
    cam.location = Vector((math.sin(a)*r, -math.cos(a)*r, 0.75))
    cam.rotation_euler = (center - cam.location).to_track_quat("-Z","Y").to_euler()
    scn.render.filepath = os.path.join(OUT, "isl_%s.png" % tag)
    bpy.ops.render.render(write_still=True)

legend = {}
for r in top:
    c = palette[r]
    hexs = "#%02X%02X%02X" % tuple(int(round(v*255)) for v in c)
    legend[str(idof[r])] = hexs
json.dump(legend, open(os.path.join(OUT, "island_legend.json"), "w"), indent=1)
print("DSHISL " + json.dumps({"roots": len(roots), "top": 48, "legend0": legend["0"]}, ensure_ascii=False))
