# -*- coding: utf-8 -*-
"""s39_mpfb_body.py — 用 MPFB2（MakeHuman）生成通用女性身体底模，作为 S39j 人体替代。

为什么用它：MPFB basemesh 是四边面、~19k 顶点、解剖正确、CC0 资产，比此前程序化
放样+体素重网格造出来的身体更适合蒙皮与换装。

用法（Windows，Blender 4.5）：
    blender -b --factory-startup --python Tools/art/s39_mpfb_body.py -- --stage build
    blender -b --factory-startup --python Tools/art/s39_mpfb_body.py -- --stage render
    blender -b --factory-startup --python Tools/art/s39_mpfb_body.py -- --stage all

产物（Art/TripoAssets/S39/parts/）：
    char_base_mpfb.glb        导出的底模（GLB，Y-up，脚底 z=0）
    char_base_mpfb.blend      Blender 源文件
    mpfb_body_{front,q34,left,back}.png   四视图验收图
"""
import bpy
import os
import sys
import json
import math
from mathutils import Vector

OUT = r"E:\gameset\Art\TripoAssets\S39\parts"
TARGET_H = 1.70          # 目标身高（米）
ADDON = "bl_ext.user_default.mpfb"

# MPFB 的身高是宏参数而非厘米：实测 0.0 -> 1.353 m，1.0 -> 2.379 m（线性，斜率约 1.026 m/单位）
H_SLOPE = 1.026
H_BASE = 1.353

MACRO = {
    "gender": 1.0,        # 1.0 = 女性
    "age": 0.30,          # 偏年轻
    "muscle": 0.24,
    "weight": 0.46,
    "proportions": 0.62,
    "cupsize": 0.62,
    "firmness": 0.55,
    "race": {"asian": 0.55, "caucasian": 0.25, "african": 0.0},
}

VIEWS = {
    "front": (1.0, 0.0, 0.06),
    "q34": (0.80, -0.62, 0.10),
    "left": (0.0, -1.0, 0.06),
    "back": (-1.0, 0.0, 0.06),
}


def arg(key, default=""):
    argv = sys.argv
    if "--" in argv:
        argv = argv[argv.index("--") + 1:]
    else:
        argv = []
    for i, a in enumerate(argv):
        if a == "--" + key:
            return argv[i + 1] if i + 1 < len(argv) else ""
    return default


def log(*a):
    print("DSH:", *a, flush=True)


def enable():
    import addon_utils
    addon_utils.enable(ADDON, default_set=True, handle_error=None)


def fresh():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    enable()


# ---------------------------------------------------------------- build

def build():
    fresh()
    from bl_ext.user_default.mpfb.services.humanservice import HumanService

    macro = dict(MACRO)
    macro["height"] = (TARGET_H - H_BASE) / H_SLOPE
    h = HumanService.create_human(mask_helpers=False, detailed_helpers=False,
                                  extra_vertex_groups=False, feet_on_ground=True,
                                  scale=0.1, macro_detail_dict=macro)
    objs = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    h = h if h is not None else objs[0]
    log("CREATED", h.name, "verts", len(h.data.vertices), "polys", len(h.data.polygons))

    # basemesh 里带 HelperGeometry / JointCubes 两组辅助几何（外观像长裙 + 关节方块），
    # 必须删掉，否则导出件不是人体。
    bpy.ops.object.select_all(action="DESELECT")
    h.select_set(True)
    bpy.context.view_layer.objects.active = h
    try:
        bpy.ops.mpfb.delete_helpers()
        log("HELPERS_DELETED verts %d polys %d" % (len(h.data.vertices), len(h.data.polygons)))
    except Exception as e:
        log("HELPERS_ERR", type(e).__name__, str(e)[:200])
    log("GROUPS", [g.name for g in h.vertex_groups])

    # 精确归一到目标身高，脚底落到 z=0
    bpy.context.view_layer.update()
    zs = [(h.matrix_world @ v.co).z for v in h.data.vertices]
    zmin, zmax = min(zs), max(zs)
    k = TARGET_H / (zmax - zmin)
    if abs(k - 1.0) > 0.002:
        h.scale = (k, k, k)
        bpy.ops.object.select_all(action="DESELECT")
        h.select_set(True)
        bpy.context.view_layer.objects.active = h
        bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
        log("SCALED", round(k, 5))
    bpy.context.view_layer.update()
    zs = [(h.matrix_world @ v.co).z for v in h.data.vertices]
    dz = -min(zs)
    if abs(dz) > 1e-5:
        h.location.z += dz
        bpy.ops.object.select_all(action="DESELECT")
        h.select_set(True)
        bpy.context.view_layer.objects.active = h
        bpy.ops.object.transform_apply(location=True, rotation=False, scale=False)

    # MPFB 底模默认面向 -Y；本工程约定 +X = 正面，故绕 Z 转 +90° 后 apply
    bpy.ops.object.select_all(action="DESELECT")
    h.select_set(True)
    bpy.context.view_layer.objects.active = h
    h.rotation_euler = (0.0, 0.0, math.radians(90.0))
    bpy.ops.object.transform_apply(location=False, rotation=True, scale=False)
    bpy.context.view_layer.update()

    # 清理：只留身体
    keep = h
    keep.name = "mpfb_body"
    keep.data.name = "mpfb_body"
    for o in list(bpy.context.scene.objects):
        if o is not keep:
            bpy.data.objects.remove(o, do_unlink=True)
    for c in list(bpy.data.collections):
        if not c.objects:
            bpy.data.collections.remove(c)

    # 平滑 + 统一肤色材质
    for p in keep.data.polygons:
        p.use_smooth = True
    mat = keep.data.materials[0] if keep.data.materials else None
    if mat is None or not mat.use_nodes:
        mat = bpy.data.materials.new("MPFB_Skin")
        mat.use_nodes = True
        keep.data.materials.append(mat)
    bsdf = next((n for n in mat.node_tree.nodes if n.type == "BSDF_PRINCIPLED"), None)
    if bsdf:
        bsdf.inputs["Base Color"].default_value = (0.560, 0.410, 0.360, 1.0)
        bsdf.inputs["Roughness"].default_value = 0.55
        if "Specular IOR Level" in bsdf.inputs:
            bsdf.inputs["Specular IOR Level"].default_value = 0.35

    bpy.context.view_layer.update()
    d = keep.dimensions
    zs = [(keep.matrix_world @ v.co).z for v in keep.data.vertices]
    log("FINAL dim %.4f %.4f %.4f  z %.4f..%.4f" % (d.x, d.y, d.z, min(zs), max(zs)))
    log("FINAL verts %d polys %d quads %d" % (
        len(keep.data.vertices), len(keep.data.polygons),
        sum(1 for p in keep.data.polygons if len(p.vertices) == 4)))

    blend = os.path.join(OUT, "char_base_mpfb.blend")
    bpy.ops.wm.save_as_mainfile(filepath=blend)
    log("BLEND", blend, os.path.getsize(blend))
    glb = export_glb(keep)
    return keep, glb


def rigged():
    """给底模加 MPFB 默认骨架（163 骨，含手指），导出带骨骼的 GLB 供 UE / 姿态变换使用。"""
    blend = os.path.join(OUT, "char_base_mpfb.blend")
    bpy.ops.wm.open_mainfile(filepath=blend)
    enable()   # open_mainfile 之后必须重新启用 MPFB，否则 services 导入会拿到 None
    body = bpy.data.objects.get("mpfb_body")
    if body is None:
        body = [o for o in bpy.context.scene.objects if o.type == "MESH"][0]
    from bl_ext.user_default.mpfb.services.humanservice import HumanService
    arm = HumanService.add_builtin_rig(body, "default", import_weights=True)
    log("RIG", arm.name, "bones", len(arm.data.bones))

    saved = os.path.join(OUT, "char_base_mpfb_rigged.blend")
    bpy.ops.wm.save_as_mainfile(filepath=saved)
    log("BLEND_RIGGED", saved, os.path.getsize(saved))

    glb = os.path.join(OUT, "char_base_mpfb_rigged.glb")
    bpy.ops.object.select_all(action="DESELECT")
    for o in bpy.context.scene.objects:
        o.select_set(o in (body, arm))
    bpy.context.view_layer.objects.active = body
    bpy.ops.export_scene.gltf(filepath=glb, export_format="GLB", use_selection=True,
                              export_apply=False, export_yup=True, export_skins=True)
    log("EXPORT_RIGGED", glb, os.path.getsize(glb))
    return glb


def export_glb(obj):
    path = os.path.join(OUT, "char_base_mpfb.glb")
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    for o in bpy.context.scene.objects:
        o.select_set(o is obj)
    bpy.ops.export_scene.gltf(filepath=path, export_format="GLB", use_selection=True,
                              export_apply=True, export_yup=True)
    log("EXPORT", path, os.path.getsize(path))
    return path


# ---------------------------------------------------------------- render

def setup_render(w, h):
    sc = bpy.context.scene
    sc.render.engine = "BLENDER_EEVEE_NEXT"
    sc.render.resolution_x = w
    sc.render.resolution_y = h
    sc.render.resolution_percentage = 100
    sc.render.film_transparent = False
    sc.render.image_settings.file_format = "PNG"
    try:
        sc.eevee.taa_render_samples = 48
    except Exception:
        pass
    sc.view_settings.view_transform = "AgX"
    sc.view_settings.look = "AgX - Medium High Contrast"
    sc.view_settings.exposure = -0.15

    world = bpy.data.worlds.new("W") if sc.world is None else sc.world
    sc.world = world
    world.use_nodes = True
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs[0].default_value = (0.62, 0.63, 0.66, 1.0)
        bg.inputs[1].default_value = 1.0

    for name, loc, energy, size, color in (
        ("key", Vector((3.2, -2.6, 3.4)), 90.0, 3.5, (1.0, 0.97, 0.92)),
        ("fill", Vector((-3.4, -2.2, 1.5)), 34.0, 5.0, (0.86, 0.90, 1.0)),
        ("rim", Vector((-1.3, 3.4, 2.8)), 60.0, 3.5, (0.95, 0.96, 1.0)),
    ):
        ld = bpy.data.lights.new(name, "AREA")
        ld.energy = energy
        ld.size = size
        ld.color = color
        lo = bpy.data.objects.new(name, ld)
        bpy.context.scene.collection.objects.link(lo)
        lo.location = loc
        direction = Vector((0.0, 0.0, 1.15)) - loc
        lo.rotation_euler = direction.to_track_quat("-Z", "Y").to_euler()


def bbox_of(objs):
    lo = Vector((1e9, 1e9, 1e9))
    hi = Vector((-1e9, -1e9, -1e9))
    for o in objs:
        for c in o.bound_box:
            w = o.matrix_world @ Vector(c)
            for i in range(3):
                lo[i] = min(lo[i], w[i])
                hi[i] = max(hi[i], w[i])
    return lo, hi


def aim_camera(cam, view, lo, hi, w, h, pad=1.10):
    d = Vector(VIEWS[view]).normalized()
    ctr = (lo + hi) * 0.5
    cam.location = ctr + d * 6.0
    cam.rotation_euler = (-d).to_track_quat("-Z", "Y").to_euler()
    # ortho_scale 对应渲染长边
    right = cam.rotation_euler.to_matrix() @ Vector((1, 0, 0))
    up = cam.rotation_euler.to_matrix() @ Vector((0, 1, 0))
    half_w = half_h = 0.0
    for o in bpy.context.scene.objects:
        if o.type != "MESH" or o.hide_render:
            continue
        for c in o.bound_box:
            p = o.matrix_world @ Vector(c) - ctr
            half_w = max(half_w, abs(p.dot(right)))
            half_h = max(half_h, abs(p.dot(up)))
    aspect = w / h
    need = max(half_h * 2.0, half_w * 2.0 / aspect) * pad
    cam.data.type = "ORTHO"
    cam.data.ortho_scale = max(need, 0.5)
    return cam.data.ortho_scale


def render():
    blend = os.path.join(OUT, "char_base_mpfb.blend")
    if os.path.exists(blend):
        bpy.ops.wm.open_mainfile(filepath=blend)
    elif not [o for o in bpy.context.scene.objects if o.type == "MESH"]:
        build()
    mesh = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    W, H = 900, 1100
    setup_render(W, H)
    cam_data = bpy.data.cameras.new("qa_cam")
    cam = bpy.data.objects.new("qa_cam", cam_data)
    bpy.context.scene.collection.objects.link(cam)
    bpy.context.scene.camera = cam
    lo, hi = bbox_of(mesh)
    for view in VIEWS:
        ortho = aim_camera(cam, view, lo, hi, W, H)
        path = os.path.join(OUT, "mpfb_body_%s.png" % view)
        bpy.context.scene.render.filepath = path
        bpy.ops.render.render(write_still=True)
        log("RENDER", path, "ortho=%.3f" % ortho)


# ---------------------------------------------------------------- main

def main():
    stage = arg("stage", "all")
    if stage in ("build", "all"):
        build()
    if stage in ("rig", "all"):
        rigged()
    if stage in ("render", "all"):
        render()
    log("DONE")


main()
