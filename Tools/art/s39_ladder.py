# -*- coding: utf-8 -*-
"""S39j 分段验收梯子：从头顶到脚 12 个固定正交特写，一段一张图。

为什么要这个：全身图上看不出「下巴没了」「胯是块平板」这种局部缺陷，
放大到全身再截图又要来回猜。梯子把 12 个段位写死成表，改哪一段就重出哪一段。

数据源默认是**交付件** `char_body_full.glb`（不是 `person_body.blend`）——
交付件才是要验的东西；出图前套 `s39_tex` 的两条修正（贴图 Factor、BodySkin 顶点色），
否则皮肤会渲成纯白、头发会发橄榄。

用法：
    blender -b --factory-startup --python Tools/art/s39_ladder.py
    blender -b --factory-startup --python Tools/art/s39_ladder.py -- --only 01_head,06_hip
    python Tools/art/s39_sheet.py            # 拼 lad_sheet.png
"""

import bpy
import os
import sys
from mathutils import Vector

PARTS = r"E:\gameset\Art\TripoAssets\S39\parts"
GLB = os.path.join(PARTS, "char_body_full.glb")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

ARGV = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
W, H = 560, 560

# (名字, 中心, 视线方向, 正交尺度)
LADDER = [
    ("01_head",     (0.190, -0.030, 1.548), (1.00, -0.22, 0.06), 0.42),
    ("02_neck",     (0.190,  0.000, 1.420), (0.90, -0.40, 0.12), 0.30),
    ("03_shoulder", (0.190,  0.120, 1.330), (0.55, -0.70, 0.48), 0.40),
    ("04_chest",    (0.205,  0.050, 1.240), (0.90, -0.45, 0.16), 0.45),
    ("05_waist",    (0.190,  0.080, 1.080), (0.85, -0.50, 0.12), 0.42),
    ("06_hip",      (0.210,  0.150, 0.870), (0.70, -0.65, 0.25), 0.55),
    ("07_thigh",    (0.260,  0.160, 0.720), (0.75, -0.60, 0.20), 0.45),
    ("08_knee",     (0.240,  0.130, 0.520), (0.80, -0.55, 0.20), 0.40),
    ("09_shin",     (0.200,  0.100, 0.340), (0.80, -0.55, 0.20), 0.45),
    ("10_ankle",    (0.300,  0.150, 0.160), (0.80, -0.50, 0.26), 0.34),
    ("11_foot",     (0.400,  0.200, 0.100), (0.85, -0.42, 0.32), 0.32),
    ("12_hand_l",   (0.215,  0.208, 1.575), (0.55, -0.80, 0.18), 0.30),
]


def arg(k, d=""):
    if "--" + k in ARGV:
        i = ARGV.index("--" + k)
        if i + 1 < len(ARGV):
            return ARGV[i + 1]
    return d


def log(*a):
    print("DSH:", *a, flush=True)


bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=GLB)
meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
log("MESHES", [o.name for o in meshes])

from s39_tex import restore_base_color, fix_skin_mix  # noqa: E402
log("DEFACTOR", restore_base_color(meshes))
fix_skin_mix(meshes)

sc = bpy.context.scene
sc.render.engine = "BLENDER_EEVEE_NEXT"
sc.render.resolution_x, sc.render.resolution_y = W, H
sc.view_settings.view_transform = "AgX"
sc.view_settings.look = "AgX - Medium High Contrast"
sc.view_settings.exposure = -0.90
if sc.world is None:
    sc.world = bpy.data.worlds.new("W")
sc.world.use_nodes = True
bg = sc.world.node_tree.nodes["Background"]
bg.inputs[0].default_value = (0.42, 0.44, 0.48, 1.0)
bg.inputs[1].default_value = 1.0

for nm, loc, energy, size, col in (
    ("lad_key", (2.2, -2.4, 2.6), 90, 2.4, (1.0, 0.96, 0.90)),
    ("lad_fill", (-2.4, -1.8, 1.2), 26, 3.0, (0.82, 0.89, 1.0)),
    ("lad_rim", (-0.6, 2.8, 2.2), 60, 2.2, (0.94, 0.97, 1.0)),
):
    ld = bpy.data.lights.new(nm, type="AREA")
    ld.energy = energy
    ld.size = size
    ld.color = col
    lo = bpy.data.objects.new(nm, ld)
    sc.collection.objects.link(lo)
    lo.location = loc
    lo.rotation_euler = (Vector((0.2, 0.1, 1.0)) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()

cd = bpy.data.cameras.new("lad")
cd.type = "ORTHO"
cam = bpy.data.objects.new("lad", cd)
sc.collection.objects.link(cam)
sc.camera = cam

only = arg("only", "")
pick = [row for row in LADDER if not only or row[0] in only.split(",")]
for name, ctr, d, scale in pick:
    ctr = Vector(ctr)
    cam.location = ctr + Vector(d).normalized() * 6.0
    cam.rotation_euler = (ctr - cam.location).to_track_quat("-Z", "Y").to_euler()
    cd.ortho_scale = scale
    sc.render.filepath = os.path.join(PARTS, "lad_%s.png" % name)
    bpy.ops.render.render(write_still=True)
    log("LAD", name, scale)
log("DONE", len(pick))
