# -*- coding: utf-8 -*-
"""S39j v7：把 char_outfit 拆成「一件件可穿脱的衣物」。

每件单独导出 GLB + 单独渲染，再出一张一字排开的旧衣陈列图。
渲染改用 EEVEE（Workbench 的 TEXTURE 模式只认最后一个贴图节点，会显示成灰白，
  Tripo 材质的 Base Color 走的是 Mix(贴图, 顶点色)，所以必须用 EEVEE）。

用法
----
    blender -b --factory-startup --python Tools/art/s39_garment.py -- --stage all
"""

import bpy
import json
import math
import os
import sys
from mathutils import Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import s39_tex

PARTS = r"E:\gameset\Art\TripoAssets\S39\parts"
SRC = os.path.join(PARTS, "char_full_parts.glb")

# 组名 -> (单件名, 中文名, 说明)
GARMENTS = [
    ("clothes", "garment_outer_top", "外套内衫（含双袖）", "灰外套 + 白内衫 + 袖筒 + 衣摆"),
    ("skirt", "garment_skirt", "裙", "裙片与裙下摆"),
    ("socks", "garment_socks", "袜", "红色长袜"),
    ("boots", "garment_boots", "靴", "绿色靴子"),
    ("glove", "garment_glove", "手套护腕", "护腕、绑带与手套"),
]

ARGV = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def arg(key, default=""):
    if "--" + key in ARGV:
        i = ARGV.index("--" + key)
        if i + 1 < len(ARGV):
            return ARGV[i + 1]
    return default


def log(*a):
    print("DSH:", *a, flush=True)


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def load_parts():
    bpy.ops.import_scene.gltf(filepath=SRC)
    objs = {}
    for o in list(bpy.context.scene.objects):
        if o.type != "MESH":
            continue
        n = o.name
        for suf in (".001", ".002", ".003"):
            if n.endswith(suf):
                n = n[: -len(suf)]
        objs[n.replace("part_", "")] = o
    s39_tex.restore_base_color()
    return objs


def setup_render(w, h, samples=24):
    sc = bpy.context.scene
    sc.render.engine = "BLENDER_EEVEE_NEXT"
    try:
        sc.eevee.taa_render_samples = samples
    except Exception:
        pass
    sc.render.film_transparent = False
    sc.render.resolution_x = w
    sc.render.resolution_y = h
    sc.render.resolution_percentage = 100
    sc.view_settings.view_transform = "AgX"
    sc.view_settings.look = "AgX - Medium High Contrast"
    sc.view_settings.exposure = -0.35
    if sc.world is None:
        sc.world = bpy.data.worlds.new("W")
    sc.world.use_nodes = True
    bg = sc.world.node_tree.nodes["Background"]
    bg.inputs[0].default_value = (0.62, 0.63, 0.66, 1.0)
    bg.inputs[1].default_value = 1.0

    cd = bpy.data.cameras.new("Cam")
    cd.type = "ORTHO"
    cam = bpy.data.objects.new("Cam", cd)
    sc.collection.objects.link(cam)
    sc.camera = cam

    def light(name, loc, energy, size, color=(1, 1, 1)):
        ld = bpy.data.lights.new(name, "AREA")
        ld.energy = energy
        ld.size = size
        ld.color = color
        lo = bpy.data.objects.new(name, ld)
        sc.collection.objects.link(lo)
        lo.location = loc
        lo.rotation_euler = (0, 0, 0)
        return lo

    # 三点光：光位跟随相机方向，用 track 约束更省事
    for nm, offs, en, sz, col in [
        ("key", Vector((3.0, -2.4, 3.2)), 55, 4.0, (1.0, 0.97, 0.92)),
        ("fill", Vector((-3.2, -2.0, 1.4)), 20, 5.0, (0.86, 0.90, 1.0)),
        ("rim", Vector((-1.2, 3.2, 2.6)), 40, 4.0, (0.95, 0.96, 1.0)),
    ]:
        lo = light(nm, Vector((0, 0, 1.0)) + offs, en, sz, col)
        c = lo.constraints.new("TRACK_TO")
        c.track_axis = "TRACK_NEGATIVE_Z"
        c.up_axis = "UP_Y"
        tgt = bpy.data.objects.new("tgt_" + nm, None)
        tgt.location = (0.0, 0.0, 0.95)
        sc.collection.objects.link(tgt)
        lo.constraints["Track To"].target = tgt
    return sc, cam


VIEWS = {"front": (1.0, 0.0, 0.06), "q34": (0.80, -0.62, 0.10), "left": (0.0, -1.0, 0.06)}


def dense_pts(limit=40000):
    """按顶点取包围盒，剔除离群岛（靴子有零星高 z 碎片，用 bound_box 会把画幅撑到看不见主体）。"""
    sc = bpy.context.scene
    pts = []
    for o in sc.objects:
        if o.type != "MESH" or o.hide_render:
            continue
        mw = o.matrix_world
        vs = o.data.vertices
        stride = max(1, len(vs) // max(1, limit // 5))
        for i in range(0, len(vs), stride):
            pts.append(mw @ vs[i].co)
    if not pts:
        return pts
    arr = sorted(pts, key=lambda p: p.x)
    import statistics
    med = Vector((statistics.median(p.x for p in pts),
                  statistics.median(p.y for p in pts),
                  statistics.median(p.z for p in pts)))
    mad = [statistics.median(abs(p[i] - med[i]) for p in pts) for i in range(3)]
    out = []
    for p in pts:
        if all(abs(p[i] - med[i]) <= max(mad[i] * 3.0, 0.05) for i in range(3)):
            out.append(p)
    return out or pts


def aim(cam, view, pad=1.10, dense=False):
    sc = bpy.context.scene
    pts = dense_pts() if dense else []
    if not pts:
        for o in sc.objects:
            if o.type != "MESH" or o.hide_render:
                continue
            for c in o.bound_box:
                pts.append(o.matrix_world @ Vector(c))
    if not pts:
        return
    xs = [p.x for p in pts]
    ys = [p.y for p in pts]
    zs = [p.z for p in pts]
    lo = Vector((min(xs), min(ys), min(zs)))
    hi = Vector((max(xs), max(ys), max(zs)))
    ctr = (lo + hi) / 2.0
    base = Vector(VIEWS[view])
    base.normalize()
    cam.location = ctr + base * 14.0
    cam.rotation_euler = (ctr - cam.location).to_track_quat("-Z", "Y").to_euler()
    aspect = sc.render.resolution_x / float(sc.render.resolution_y)
    cam.data.ortho_scale = max(hi.x - lo.x, hi.y - lo.y, (hi.z - lo.z) * aspect) * pad


def shot(path, view, w, h, pad=1.10, dense=False):
    sc, cam = setup_render(w, h)
    aim(cam, view, pad, dense)
    sc.render.filepath = path
    bpy.ops.render.render(write_still=True)
    log("RENDER", path)


def hide_all():
    for o in bpy.context.scene.objects:
        if o.type == "MESH":
            o.hide_render = True


def show(keep):
    for o in bpy.context.scene.objects:
        if o.type == "MESH":
            o.hide_render = o.name not in keep


def main():
    reset()
    objs = load_parts()
    report = {"outfit_groups": [g for g, _, _, _ in GARMENTS], "pieces": []}

    for g, fn, zh, desc in GARMENTS:
        o = objs.get(g)
        if not o:
            log("MISSING", g)
            continue
        # 导出单件
        bpy.ops.object.select_all(action="DESELECT")
        o.select_set(True)
        bpy.context.view_layer.objects.active = o
        p = os.path.join(PARTS, fn + ".glb")
        bpy.ops.export_scene.gltf(filepath=p, export_format="GLB", use_selection=True,
                                  export_apply=True, export_yup=True)
        tris = sum(len(pg.vertices) - 2 for pg in o.data.polygons)
        bb = [o.matrix_world @ Vector(c) for c in o.bound_box]
        report["pieces"].append({
            "group": g, "file": os.path.basename(p), "zh": zh, "desc": desc,
            "tris": tris, "bytes": os.path.getsize(p),
            "bbox_lo": [round(min(v[i] for v in bb), 4) for i in range(3)],
            "bbox_hi": [round(max(v[i] for v in bb), 4) for i in range(3)],
        })
        log("EXPORT", p, os.path.getsize(p), "tris", tris)

        # 单件渲染
        hide_all()
        o.hide_render = False
        nm = fn.replace("garment_", "")
        shot(os.path.join(PARTS, "garment_%s_q34.png" % nm), "q34", 760, 980, 1.24, True)
        shot(os.path.join(PARTS, "garment_%s_front.png" % nm), "front", 760, 980, 1.24, True)

    # 一字排开
    keep = []
    for k, (g, fn, zh, desc) in enumerate(GARMENTS):
        o = objs.get(g)
        if not o:
            continue
        o.location = Vector((0.0, 0.0, 0.0))
        o.location.y = (k - (len(GARMENTS) - 1) / 2.0) * 0.62
        keep.append(o.name)
    bpy.context.view_layer.update()
    show(set(keep))
    shot(os.path.join(PARTS, "garment_row_q34.png"), "q34", 2200, 1200, 1.06)
    shot(os.path.join(PARTS, "garment_row_front.png"), "front", 2200, 1200, 1.06)

    json.dump(report, open(os.path.join(PARTS, "garment_manifest.json"), "w", encoding="utf-8"),
              ensure_ascii=False, indent=1)
    log("MANIFEST", os.path.join(PARTS, "garment_manifest.json"))
    log("DONE")


main()
