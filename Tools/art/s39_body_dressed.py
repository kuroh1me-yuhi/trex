# -*- coding: utf-8 -*-
"""S39j v7：把重建好的人体穿上 5 件衣物 + 道具，出穿衣核对图（EEVEE）。

人体本身已经含 face/hair/legs/arm_skin，所以导入 char_full_parts.glb 后要把这四组隐藏，
只叠穿戴与道具，避免同位置双面打架（z-fighting）。

用法
----
    blender -b --factory-startup --python Tools/art/s39_body_dressed.py -- --stage dressed
"""

import bpy
import os
import sys
from mathutils import Vector

PARTS = r"E:\gameset\Art\TripoAssets\S39\parts"
BODY = os.path.join(PARTS, "char_body_full.glb")
WEAR = os.path.join(PARTS, "char_full_parts.glb")
BODY_GROUPS = {"face", "hair", "legs", "arm_skin"}

ARGV = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def arg(k, d=""):
    if "--" + k in ARGV:
        i = ARGV.index("--" + k)
        if i + 1 < len(ARGV):
            return ARGV[i + 1]
    return d


def log(*a):
    print("DSH:", *a, flush=True)


bpy.ops.wm.read_factory_settings(use_empty=True)

bpy.ops.import_scene.gltf(filepath=BODY)
for o in bpy.context.scene.objects:
    if o.type == "MESH":
        o.name = "person_body"

bpy.ops.import_scene.gltf(filepath=WEAR)
wear = []
for o in list(bpy.context.scene.objects):
    if o.type != "MESH":
        continue
    n = o.name
    for suf in (".001", ".002", ".003"):
        if n.endswith(suf):
            n = n[: -len(suf)]
    n = n.replace("part_", "")
    if n in BODY_GROUPS:
        o.hide_render = True
        o.hide_viewport = True
    else:
        wear.append(n)
log("WEAR", sorted(wear))

sc = bpy.context.scene
sc.render.engine = "BLENDER_EEVEE_NEXT"
try:
    sc.eevee.taa_render_samples = 32
except Exception:
    pass
sc.view_settings.view_transform = "AgX"
sc.view_settings.look = "AgX - Medium High Contrast"
sc.view_settings.exposure = -0.35
if sc.world is None:
    sc.world = bpy.data.worlds.new("W")
sc.world.use_nodes = True
bg = sc.world.node_tree.nodes["Background"]
bg.inputs[0].default_value = (0.60, 0.62, 0.66, 1.0)
bg.inputs[1].default_value = 1.0

cd = bpy.data.cameras.new("Cam")
cd.type = "ORTHO"
cam = bpy.data.objects.new("Cam", cd)
sc.collection.objects.link(cam)
sc.camera = cam
for nm, loc, en, sz, col in [
    ("key", Vector((2.6, -2.2, 3.0)), 55, 4.0, (1.0, 0.97, 0.92)),
    ("fill", Vector((-2.8, -1.8, 1.3)), 20, 5.0, (0.86, 0.90, 1.0)),
    ("rim", Vector((-1.0, 2.8, 2.3)), 40, 4.0, (0.95, 0.96, 1.0)),
]:
    ld = bpy.data.lights.new(nm, "AREA")
    ld.energy = en
    ld.size = sz
    ld.color = col
    lo = bpy.data.objects.new(nm, ld)
    sc.collection.objects.link(lo)
    lo.location = Vector((0, 0, 1.0)) + loc
    c = lo.constraints.new("TRACK_TO")
    c.track_axis = "TRACK_NEGATIVE_Z"
    c.up_axis = "UP_Y"
    tgt = bpy.data.objects.new("tgt_" + nm, None)
    tgt.location = (0.0, 0.0, 1.0)
    sc.collection.objects.link(tgt)
    c.target = tgt

VIEWS = {"front": (1.0, 0.0, 0.06), "q34": (0.80, -0.62, 0.10), "left": (0.0, -1.0, 0.06)}


def shot(path, view, w=1300, h=1560, pad=1.10):
    sc.render.resolution_x = w
    sc.render.resolution_y = h
    pts = []
    for o in sc.objects:
        if o.type != "MESH" or o.hide_render:
            continue
        for c2 in o.bound_box:
            pts.append(o.matrix_world @ Vector(c2))
    lo = Vector((min(p.x for p in pts), min(p.y for p in pts), min(p.z for p in pts)))
    hi = Vector((max(p.x for p in pts), max(p.y for p in pts), max(p.z for p in pts)))
    ctr = (lo + hi) / 2.0
    cam.location = ctr + Vector(VIEWS[view]).normalized() * 14.0
    cam.rotation_euler = (ctr - cam.location).to_track_quat("-Z", "Y").to_euler()
    aspect = w / float(h)
    cam.data.ortho_scale = max(hi.x - lo.x, hi.y - lo.y, (hi.z - lo.z) * aspect) * pad
    sc.render.filepath = path
    bpy.ops.render.render(write_still=True)
    log("RENDER", path)


shot(os.path.join(PARTS, "bodyv3_dressed_front.png"), "front")
shot(os.path.join(PARTS, "bodyv3_dressed_q34.png"), "q34")
log("DONE")
