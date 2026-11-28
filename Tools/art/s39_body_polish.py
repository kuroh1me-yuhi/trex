# -*- coding: utf-8 -*-
"""S39j v7 收尾：人体平光润色（shade smooth + 轻细分只在纯肤色部分）。

body-builder 交的 `char_body_full.glb` 是 voxel remesh 出来的多面体感网格：
几何连续、比例正确，但面法线是平的，渲染像低模。这里做两步：
 1. 全部面 `use_smooth = True`（消除块面感，不改几何）；
 2. 只对**纯肤色材质**的面做一次 Subdivision level 1（源贴图部分不动，避免破坏贴图 UV 密度）。
再出 EEVEE 裸体/穿衣各两张，供验收。

用法
----
    blender -b --factory-startup --python Tools/art/s39_body_polish.py -- --stage polish
"""

import bpy
import os
import sys
from mathutils import Vector

PARTS = r"E:\gameset\Art\TripoAssets\S39\parts"
SRC = os.path.join(PARTS, "char_body_full.glb")

ARGV = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def arg(k, d=""):
    if "--" + k in ARGV:
        i = ARGV.index("--" + k)
        if i + 1 < len(ARGV):
            return ARGV[i + 1]
    return d


def log(*a):
    print("DSH:", *a, flush=True)


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def import_body():
    bpy.ops.import_scene.gltf(filepath=SRC)
    meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    log("IMPORTED", [(o.name, len(o.data.polygons)) for o in meshes])
    return meshes


def skin_slot(objs):
    """找到纯肤色材质名（不是 tripo_ 开头的那个）。"""
    for o in objs:
        for m in o.data.materials:
            if m and not m.name.startswith("tripo_"):
                return m.name
    return None


def smooth_all(objs):
    for o in objs:
        me = o.data
        for p in me.polygons:
            p.use_smooth = True
        me.update()
        log("SMOOTH", o.name, len(me.polygons))


def subdiv_skin(objs, mat_name):
    """只把肤色部分的网格细分一次。"""
    for o in objs:
        me = o.data
        idx = None
        for i, m in enumerate(me.materials):
            if m and m.name == mat_name:
                idx = i
                break
        if idx is None:
            continue
        # 按材质选面
        bpy.ops.object.select_all(action="DESELECT")
        o.select_set(True)
        bpy.context.view_layer.objects.active = o
        bpy.ops.object.mode_set(mode="OBJECT")
        for p in me.polygons:
            p.select = (p.material_index == idx)
        before = len(me.polygons)
        mod = o.modifiers.new("sub", "SUBSURF")
        mod.levels = 1
        mod.render_levels = 1
        mod.use_limit_surface = False
        # 细分整个对象会连贴图部分一起细分，代价大且破坏 UV 密度
        # 因此改用 bmesh 局部细分：只对材质面所属的边做 subdivide
        o.modifiers.remove(mod)
        import bmesh
        bm = bmesh.new()
        bm.from_mesh(me)
        bm.faces.ensure_lookup_table()
        target_faces = [f for f in bm.faces if f.material_index == idx]
        faces_n = len(bm.faces)
        bmesh.ops.subdivide_edges(
            bm,
            edges=list({e for f in target_faces for e in f.edges}),
            cuts=1,
            use_grid_fill=True,
        )
        bm.to_mesh(me)
        bm.free()
        for p in me.polygons:
            p.use_smooth = True
        me.update()
        log("SUBDIV", o.name, "faces", faces_n, "->", len(me.polygons))


# ------------------------------------------------------------------ 渲染
def setup(w, h):
    sc = bpy.context.scene
    sc.render.engine = "BLENDER_EEVEE_NEXT"
    try:
        sc.eevee.taa_render_samples = 24
    except Exception:
        pass
    sc.render.resolution_x = w
    sc.render.resolution_y = h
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
    return sc, cam


VIEWS = {"front": (1.0, 0.0, 0.06), "q34": (0.80, -0.62, 0.10), "left": (0.0, -1.0, 0.06)}


def aim(cam, view, pad=1.12):
    sc = bpy.context.scene
    pts = []
    for o in sc.objects:
        if o.type != "MESH" or o.hide_render:
            continue
        for c2 in o.bound_box:
            pts.append(o.matrix_world @ Vector(c2))
    if not pts:
        return
    lo = Vector((min(p.x for p in pts), min(p.y for p in pts), min(p.z for p in pts)))
    hi = Vector((max(p.x for p in pts), max(p.y for p in pts), max(p.z for p in pts)))
    ctr = (lo + hi) / 2.0
    base = Vector(VIEWS[view]).normalized()
    cam.location = ctr + base * 14.0
    cam.rotation_euler = (ctr - cam.location).to_track_quat("-Z", "Y").to_euler()
    aspect = sc.render.resolution_x / float(sc.render.resolution_y)
    cam.data.ortho_scale = max(hi.x - lo.x, hi.y - lo.y, (hi.z - lo.z) * aspect) * pad


def shot(path, view, w=1400, h=1600, pad=1.12):
    sc, cam = setup(w, h)
    aim(cam, view, pad)
    sc.render.filepath = path
    bpy.ops.render.render(write_still=True)
    log("RENDER", path)


def main():
    reset()
    objs = import_body()
    mat = skin_slot(objs)
    log("SKIN MAT", mat)
    smooth_all(objs)
    if mat and arg("subdiv", "1") == "1":
        subdiv_skin(objs, mat)

    # 合并成一个对象再导出
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    if len(objs) > 1:
        bpy.ops.object.join()
    body = bpy.context.view_layer.objects.active
    body.name = "person_body"
    tris = sum(len(p.vertices) - 2 for p in body.data.polygons)
    log("FINAL", "verts", len(body.data.vertices), "tris", tris, "mats", len(body.data.materials))

    only = {"person_body"}
    for o in bpy.context.scene.objects:
        if o.type == "MESH":
            o.hide_render = o.name not in only
    shot(os.path.join(PARTS, "bodyv3_naked_front.png"), "front")
    shot(os.path.join(PARTS, "bodyv3_naked_q34.png"), "q34")
    shot(os.path.join(PARTS, "bodyv3_naked_left.png"), "left")

    bpy.ops.export_scene.gltf(filepath=SRC, export_format="GLB", use_selection=True,
                              export_apply=True, export_yup=True)
    log("EXPORT", SRC, os.path.getsize(SRC))


main()
