import bpy, json, os, math
from collections import defaultdict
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
def union(a,b):
    ra, rb = find(a), find(b)
    if ra != rb: parent[rb] = ra
for e in me.edges:
    union(e.vertices[0], e.vertices[1])
comps = defaultdict(list)
for i in range(n_v):
    comps[find(i)].append(i)
co = [v.co for v in me.vertices]
items = []
for root, verts in comps.items():
    xs=[co[i].x for i in verts]; ys=[co[i].y for i in verts]; zs=[co[i].z for i in verts]
    items.append({"v": len(verts),
        "bb":[round(min(xs),3),round(max(xs),3),round(min(ys),3),round(max(ys),3),round(min(zs),3),round(max(zs),3)]})
items.sort(key=lambda d:-d["v"])
res={"raw_verts":n_v,"raw_polys":len(me.polygons),"components":len(items),"top":items[:25],
     "below_500":sum(1 for i in items if i["v"]<500)}
print("DSHRAW " + json.dumps(res, ensure_ascii=False))

# quick 4-view render of raw
scn = bpy.context.scene
scn.render.engine = "BLENDER_EEVEE_NEXT"
scn.render.resolution_x = 700; scn.render.resolution_y = 900
scn.render.film_transparent = False
world = bpy.data.worlds.new("W"); world.use_nodes = True
world.node_tree.nodes["Background"].inputs[0].default_value = (0.05,0.05,0.06,1)
world.node_tree.nodes["Background"].inputs[1].default_value = 1.0
scn.world = world
for nm, loc, rot, energy in [("K",(2.5,-2.5,3.0),(0,0,0),900),("F",(-3,-1.5,1.6),(0,0,0),400),("R",(0,3.5,2.2),(0,0,0),500)]:
    l = bpy.data.lights.new(nm,"AREA"); l.energy=energy; l.size=3.0
    o = bpy.data.objects.new(nm,l); o.location=loc
    d = Vector((0,0,0.03)) - Vector(loc)
    o.rotation_euler = d.to_track_quat("-Z","Y").to_euler()
    bpy.context.collection.objects.link(o)
cam_data = bpy.data.cameras.new("C"); cam_data.lens = 60
cam = bpy.data.objects.new("C", cam_data); bpy.context.collection.objects.link(cam); scn.camera = cam
center = Vector((0,0,0.03))
for tag, ang in [("front",0),("left",90),("back",180),("q34",35)]:
    a = math.radians(ang)
    r = 2.6
    cam.location = Vector((math.sin(a)*r, -math.cos(a)*r, 0.55))
    cam.rotation_euler = (center - cam.location).to_track_quat("-Z","Y").to_euler()
    scn.render.filepath = os.path.join(OUT, "raw_%s.png" % tag)
    bpy.ops.render.render(write_still=True)
print("DSHRAW_DONE")
