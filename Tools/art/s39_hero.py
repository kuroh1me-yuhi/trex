# -*- coding: utf-8 -*-
"""S39j 展示图：把人物 + 穿戴 + 道具合成「英雄图」与 6 帧转台。

与 s39_assembly.py 的区别：那个是**复核**用的四视图（正交、平光、只为看清缺陷），
这个是**给人看**的展示图（透视 85mm、三点光 + 轮廓光、暖冷对比、轻微景深）。

用法：
    blender -b --factory-startup --python Tools/art/s39_hero.py -- --stage hero
    ... --stage turn           # 6 帧转台拼一张
"""

import bpy
import math
import os
import sys
from mathutils import Vector

PARTS = r"E:\gameset\Art\TripoAssets\S39\parts"
BODY = os.path.join(PARTS, "char_body_full.glb")
WEAR = os.path.join(PARTS, "char_full_parts.glb")
OUT = PARTS
BODY_GROUPS = {"face", "hair", "legs", "arm_skin"}

ARGV = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))


def arg(k, d=""):
    if "--" + k in ARGV:
        i = ARGV.index("--" + k)
        if i + 1 < len(ARGV):
            return ARGV[i + 1]
    return d


def log(*a):
    print("DSH:", *a, flush=True)


def base_name(o):
    n = o.name
    if n.startswith("part_"):
        n = n[5:]
    if "." in n:
        n = n.split(".")[0]
    return n


def load():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=BODY)
    bpy.ops.import_scene.gltf(filepath=WEAR)
    for o in list(bpy.context.scene.objects):
        if o.type != "MESH":
            continue
        if o.name == "person_body":
            continue
        if base_name(o) in BODY_GROUPS:
            o.hide_render = True
            o.hide_viewport = True
    from s39_tex import restore_base_color, fix_skin_mix
    meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    log("DEFACTOR", restore_base_color(meshes))
    fix_skin_mix(meshes)


def setup(res=(1400, 1750)):
    sc = bpy.context.scene
    sc.render.engine = "BLENDER_EEVEE_NEXT"
    sc.render.resolution_x, sc.render.resolution_y = res
    sc.render.film_transparent = False
    sc.view_settings.view_transform = "AgX"
    sc.view_settings.look = "AgX - Medium High Contrast"
    sc.view_settings.exposure = -0.55
    sc.eevee.use_raytracing = True
    world = bpy.data.worlds.new("W") if sc.world is None else sc.world
    sc.world = world
    world.use_nodes = True
    bg = world.node_tree.nodes["Background"]
    bg.inputs[0].default_value = (0.30, 0.32, 0.36, 1.0)   # 冷灰底
    bg.inputs[1].default_value = 1.0

    for nm, loc, energy, size, color in (
        ("key", Vector((2.4, -2.6, 2.6)), 120, 2.2, (1.0, 0.95, 0.88)),
        ("fill", Vector((-2.6, -2.0, 1.2)), 34, 3.0, (0.80, 0.88, 1.0)),
        ("rim", Vector((-0.8, 3.0, 2.2)), 90, 2.0, (0.92, 0.96, 1.0)),
        ("top", Vector((0.2, 0.4, 3.4)), 40, 2.4, (1.0, 1.0, 1.0)),
    ):
        ld = bpy.data.lights.new(nm, type="AREA")
        ld.energy = energy
        ld.size = size
        ld.color = color
        lo = bpy.data.objects.new(nm, ld)
        sc.collection.objects.link(lo)
        lo.location = loc
        lo.rotation_euler = (Vector((0, 0, 0.85)) - loc).to_track_quat("-Z", "Y").to_euler()

    cd = bpy.data.cameras.new("hero")
    cd.lens = 85.0
    cam = bpy.data.objects.new("hero", cd)
    sc.collection.objects.link(cam)
    sc.camera = cam
    # 景深：对焦在胸口，f/4 只把背景撩开一点
    cd.dof.use_dof = True
    cd.dof.aperture_fstop = 4.0
    return cam


def bounds():
    lo = Vector((1e9, 1e9, 1e9))
    hi = Vector((-1e9, -1e9, -1e9))
    for o in bpy.context.scene.objects:
        if o.type != "MESH" or o.hide_render:
            continue
        for c in o.bound_box:
            w = o.matrix_world @ Vector(c)
            for i in range(3):
                lo[i] = min(lo[i], w[i])
                hi[i] = max(hi[i], w[i])
    return lo, hi


def place(cam, yaw_deg, pad=1.30):
    """把相机放到 yaw 方向，按人物包围球 + 焦距算距离。"""
    lo, hi = bounds()
    ctr = (lo + hi) / 2
    radius = max((hi - lo).x, (hi - lo).y, (hi - lo).z) * 0.5
    sc = bpy.context.scene
    aspect = sc.render.resolution_x / sc.render.resolution_y
    cd = cam.data
    # 竖直方向要放下 height；水平要放下 width*aspect
    vfov = 2 * math.atan(0.5 * cd.sensor_width / cd.lens)
    need_v = (hi.z - lo.z) * 0.5
    need_h = max((hi - lo).x, (hi - lo).y) * 0.5
    # 以「高度」定构图：长发横向铺得比人还宽，按宽度算会把人物缩成一小团。
    # 允许两侧头发出画（pad 收紧），只保证头顶到鞋底完整。
    dist_v = need_v / math.tan(vfov / 2)
    dist_h = need_h / math.tan(vfov / 2) / aspect
    dist = max(dist_v * pad, dist_h * 0.72)
    ctr = Vector((ctr.x, ctr.y, (lo.z + hi.z) / 2))
    yaw = math.radians(yaw_deg)
    d = Vector((math.cos(yaw), math.sin(yaw), 0.10)).normalized()
    cam.location = ctr + d * dist
    cam.rotation_euler = (ctr - cam.location).to_track_quat("-Z", "Y").to_euler()
    cam.data.dof.focus_distance = (ctr - cam.location).length
    return ctr, dist


def shot(path, yaw, res=(1400, 1750), pad=1.30):
    cam = bpy.context.scene.camera
    ctr, dist = place(cam, yaw, pad)
    bpy.context.scene.render.resolution_x, bpy.context.scene.render.resolution_y = res
    bpy.context.scene.render.filepath = path
    bpy.ops.render.render(write_still=True)
    log("SHOT", path, "yaw", yaw, "dist %.2f" % dist)


reset_needed = not bpy.data.filepath
load()
setup()

if arg("stage", "hero") == "hero":
    shot(os.path.join(OUT, "hero_q34.png"), 38, (1400, 1750), 1.34)
    shot(os.path.join(OUT, "hero_front.png"), 4, (1400, 1750), 1.34)
else:
    frames = []
    for i, yaw in enumerate((0, 60, 120, 180, 240, 300)):
        p = os.path.join(OUT, "_turn_%02d.png" % i)
        shot(p, yaw, (620, 780), 1.26)
        frames.append(p)
    from PIL import Image
    ims = [Image.open(p).convert("RGB") for p in frames]
    w, h = ims[0].size
    gap = 6
    sheet = Image.new("RGB", (w * 3 + gap * 2, h * 2 + gap), (26, 28, 32))
    for i, im in enumerate(ims):
        sheet.paste(im, ((i % 3) * (w + gap), (i // 3) * (h + gap)))
    out = os.path.join(OUT, "hero_turntable.png")
    sheet.save(out)
    for p in frames:
        os.remove(p)
    log("SHEET", out, sheet.size)
log("DONE")
