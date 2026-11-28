"""S39j v17: 接入用户提供的二次元女性底模（OBJ），归一尺寸并出四视图。

用法:
  blender -b --factory-startup --python Tools/art/s39_user_body.py -- --stage build
  blender -b --factory-startup --python Tools/art/s39_user_body.py -- --stage render
  blender -b --factory-startup --python Tools/art/s39_user_body.py -- --stage all
"""
import bpy
import bmesh
import math
import os
import sys
from mathutils import Vector

OUT = r"E:\gameset\Art\TripoAssets\S39\parts"
SRC = r"C:\Users\user\Desktop\mycreate\female character2.obj"
NAME = "user_body"
TARGET_H = 1.70
SKIN = (0.560, 0.410, 0.360, 1.0)

VIEWS = {
    "front": Vector((1.0, 0.0, 0.06)),
    "q34": Vector((0.78, -0.60, 0.10)),
    "left": Vector((0.0, -1.0, 0.06)),
    "back": Vector((-1.0, 0.0, 0.06)),
}


def arg(key, default):
    a = sys.argv
    if "--" in a:
        a = a[a.index("--") + 1:]
    for i, t in enumerate(a):
        if t == "--" + key and i + 1 < len(a):
            return a[i + 1]
    return default


def log(*a):
    print("DSH:", *a, flush=True)


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def import_obj():
    bpy.ops.wm.obj_import(filepath=SRC, forward_axis="NEGATIVE_Z", up_axis="Y")
    objs = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    log("IMPORTED", len(objs), "meshes")
    return objs


def merge(objs):
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    if len(objs) > 1:
        bpy.ops.object.join()
    o = bpy.context.view_layer.objects.active
    o.name = NAME
    return o


def world_bbox(o):
    mw = o.matrix_world
    pts = [mw @ v.co for v in o.data.vertices]
    lo = Vector((min(p.x for p in pts), min(p.y for p in pts), min(p.z for p in pts)))
    hi = Vector((max(p.x for p in pts), max(p.y for p in pts), max(p.z for p in pts)))
    return lo, hi


def normalize(o):
    lo, hi = world_bbox(o)
    h = hi.z - lo.z
    s = TARGET_H / h
    log("ORIG bbox", [round(v, 4) for v in lo], [round(v, 4) for v in hi], "h", round(h, 4), "scale", round(s, 6))
    o.scale = (s, s, s)
    bpy.ops.object.select_all(action="DESELECT")
    o.select_set(True)
    bpy.context.view_layer.objects.active = o
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    lo, hi = world_bbox(o)
    cx = (lo.x + hi.x) * 0.5
    cy = (lo.y + hi.y) * 0.5
    o.location = (-cx, -cy, -lo.z)
    bpy.ops.object.transform_apply(location=True, rotation=False, scale=False)
    lo, hi = world_bbox(o)
    log("FINAL bbox", [round(v, 4) for v in lo], [round(v, 4) for v in hi])
    return lo, hi


def make_skin(o):
    mat = bpy.data.materials.get("UserBodySkin")
    if mat is None:
        mat = bpy.data.materials.new("UserBodySkin")
        mat.use_nodes = True
        nt = mat.node_tree
        bsdf = nt.nodes.get("Principled BSDF")
        bsdf.inputs["Base Color"].default_value = SKIN
        bsdf.inputs["Roughness"].default_value = 0.56
        if "Specular IOR Level" in bsdf.inputs:
            bsdf.inputs["Specular IOR Level"].default_value = 0.35
    o.data.materials.clear()
    o.data.materials.append(mat)
    return mat


def smooth_all(o):
    for p in o.data.polygons:
        p.use_smooth = True


def setup_render(w, h):
    sc = bpy.context.scene
    sc.render.engine = "BLENDER_EEVEE_NEXT"
    sc.render.resolution_x = w
    sc.render.resolution_y = h
    sc.render.resolution_percentage = 100
    sc.render.film_transparent = False
    sc.view_settings.view_transform = "AgX"
    try:
        sc.view_settings.look = "AgX - Medium High Contrast"
    except Exception:
        pass
    sc.view_settings.exposure = -0.15
    sc.eevee.taa_render_samples = 32

    world = bpy.data.worlds.new("W")
    sc.world = world
    world.use_nodes = True
    bg = world.node_tree.nodes["Background"]
    bg.inputs[0].default_value = (0.62, 0.63, 0.66, 1.0)
    bg.inputs[1].default_value = 1.0

    for name, pos, energy, size, col in (
        ("key", Vector((3.2, -2.6, 3.4)), 90.0, 3.5, (1.0, 0.97, 0.92)),
        ("fill", Vector((-3.4, -2.2, 1.5)), 34.0, 5.0, (0.86, 0.90, 1.0)),
        ("rim", Vector((-1.3, 3.4, 2.8)), 60.0, 3.5, (0.95, 0.96, 1.0)),
    ):
        ld = bpy.data.lights.new(name, type="AREA")
        ld.energy = energy
        ld.size = size
        ld.color = col
        lo = bpy.data.objects.new(name, ld)
        sc.collection.objects.link(lo)
        lo.location = pos
        d = (Vector((0, 0, 1.0)) - pos).normalized()
        lo.rotation_euler = d.to_track_quat("-Z", "Y").to_euler()

    cd = bpy.data.cameras.new("cam")
    cd.lens = 85.0
    cam = bpy.data.objects.new("cam", cd)
    sc.collection.objects.link(cam)
    sc.camera = cam
    return cam


def aim_camera(cam, ctr, dim, view, res_x, res_y, pad=1.12):
    d = VIEWS[view].normalized()
    right = d.cross(Vector((0, 0, 1)))
    if right.length < 1e-5:
        right = Vector((0, 1, 0))
    right.normalize()
    up = right.cross(d).normalized()
    corners = []
    for sx in (-0.5, 0.5):
        for sy in (-0.5, 0.5):
            for sz in (-0.5, 0.5):
                corners.append(Vector((ctr.x + sx * dim.x, ctr.y + sy * dim.y, ctr.z + sz * dim.z)))
    hw = max(abs((c - ctr).dot(right)) for c in corners)
    hh = max(abs((c - ctr).dot(up)) for c in corners)
    aspect = res_x / res_y
    need_h = max(hh, hw / aspect) * 2.0 * pad
    dist = 6.0
    ortho = need_h * dist / (2.0 * 36.0 / cam.data.lens) if False else need_h
    cam.data.type = "ORTHO"
    cam.data.ortho_scale = need_h
    cam.location = ctr + d * dist
    cam.rotation_euler = (-d).to_track_quat("-Z", "Y").to_euler()
    return need_h


def render_views(tag, views=("front", "q34", "left", "back"), w=900, h=1100):
    sc = bpy.context.scene
    objs = [o for o in sc.objects if o.type == "MESH"]
    cam = sc.camera
    lo, hi = world_bbox(objs[0])
    for o in objs[1:]:
        l2, h2 = world_bbox(o)
        lo = Vector((min(lo.x, l2.x), min(lo.y, l2.y), min(lo.z, l2.z)))
        hi = Vector((max(hi.x, h2.x), max(hi.y, h2.y), max(hi.z, h2.z)))
    ctr = (lo + hi) * 0.5
    dim = hi - lo
    sc.render.resolution_x = w
    sc.render.resolution_y = h
    for v in views:
        ortho = aim_camera(cam, ctr, dim, v, w, h)
        p = os.path.join(OUT, "usb_%s_%s.png" % (v, tag))
        sc.render.filepath = p
        bpy.ops.render.render(write_still=True)
        log("RENDER", p, "ortho", round(ortho, 3))


def landmarks(o):
    mw = o.matrix_world
    vs = [mw @ v.co for v in o.data.vertices]
    lo, hi = world_bbox(o)
    out = {}
    out["z_top"] = round(hi.z, 3)
    out["z_bottom"] = round(lo.z, 3)
    # 分高度层统计宽度（X 为宽、Y 为厚）
    for z in (0.05, 0.30, 0.50, 0.64, 0.87, 1.00, 1.20, 1.27, 1.35, 1.45, 1.55, 1.65):
        band = [v for v in vs if abs(v.z - z) < 0.012]
        if not band:
            continue
        xs = [v.x for v in band]
        ys = [v.y for v in band]
        out["z%.2f" % z] = (round(max(xs) - min(xs), 4), round(max(ys) - min(ys), 4), len(band))
    # 胯部：找两腿之间的最高点（|x|<0.03 且 z 最低的空隙顶）
    low = [v for v in vs if abs(v.x) < 0.02 and v.z < 1.0]
    if low:
        out["crotch_z"] = round(max(v.z for v in low), 3)
    # 腋下/肩：z 0.9~1.5 内 |x| 最大者的 z
    arm = [v for v in vs if v.z > 1.0]
    if arm:
        widest = max(arm, key=lambda v: abs(v.x))
        out["widest_upper_z"] = round(widest.z, 3)
        out["widest_upper_x"] = round(abs(widest.x), 3)
    return out


def band_widths(o, zs):
    mw = o.matrix_world
    vs = [mw @ v.co for v in o.data.vertices]
    out = {}
    for z in zs:
        band = [v for v in vs if abs(v.z - z) < 0.015]
        if len(band) < 8:
            out["z%.2f" % z] = None
            continue
        xs = [v.x for v in band]
        ys = [v.y for v in band]
        out["z%.2f" % z] = (round(max(xs) - min(xs), 4), round(max(ys) - min(ys), 4))
    return out


def _smoothstep(edge0, edge1, x):
    if edge1 <= edge0:
        return 1.0 if x >= edge1 else 0.0
    t = (x - edge0) / (edge1 - edge0)
    t = max(0.0, min(1.0, t))
    return t * t * (3.0 - 2.0 * t)


def _bake(o):
    bpy.ops.object.select_all(action="DESELECT")
    o.select_set(True)
    bpy.context.view_layer.objects.active = o
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)


def _matfix(o):
    n_total = 0
    for sl in o.material_slots:
        m = sl.material
        if not m or not m.use_nodes:
            continue
        for nd in m.node_tree.nodes:
            if nd.type != "MIX":
                continue
            a = nd.inputs.get("A")
            b = nd.inputs.get("B")
            if a is None or b is None:
                continue
            a_src = a.links[0].from_node.type if (a.is_linked and a.links) else None
            if a_src == "TEX_IMAGE":
                for val in (0.0, [0.0], (0.0,)):
                    try:
                        nd.inputs["Factor"].default_value = val
                        n_total += 1
                        break
                    except Exception:
                        continue
    return n_total


def stage_head():
    """把 S39 的 face + hair 原样放回（它们本来就是按 1.70 m 角色建的坐标系），
    只把身体脖子切到下巴线以下，避免头埋进脖子柱。"""
    reset()
    bpy.ops.wm.open_mainfile(filepath=os.path.join(OUT, "user_body.blend"))
    objs = [x for x in bpy.context.scene.objects if x.type == "MESH"]
    body = objs[0]
    body.name = NAME

    cut = float(arg("cut", "1.44"))
    me = body.data
    bm = bmesh.new()
    bm.from_mesh(me)
    bm.verts.ensure_lookup_table()
    kill = [v for v in bm.verts if v.co.z > cut]
    bmesh.ops.delete(bm, geom=kill, context="VERTS")
    bm.to_mesh(me)
    bm.free()
    me.update()
    log("NECK CUT at", cut, "removed", len(kill), "verts; body verts now", len(me.vertices))

    others = []
    for name in ("face", "hair"):
        glb = os.path.join(OUT, "part_%s.glb" % name)
        before = set(bpy.context.scene.objects)
        bpy.ops.import_scene.gltf(filepath=glb)
        added = [x for x in bpy.context.scene.objects if x not in before and x.type == "MESH"]
        for o in added:
            _bake(o)
            nf = _matfix(o)
            for p_ in o.data.polygons:
                p_.use_smooth = True
            log("IMPORT", name, o.name, "verts", len(o.data.vertices), "matfix", nf)
        others.extend(added)

    lo_h = Vector((1e9, 1e9, 1e9)); hi_h = Vector((-1e9, -1e9, -1e9))
    for o in others:
        l, u = world_bbox(o)
        lo_h = Vector((min(lo_h.x, l.x), min(lo_h.y, l.y), min(lo_h.z, l.z)))
        hi_h = Vector((max(hi_h.x, u.x), max(hi_h.y, u.y), max(hi_h.z, u.z)))
    log("HEAD_PAIR bbox", [round(v, 4) for v in lo_h], [round(v, 4) for v in hi_h],
        "dim", [round(v, 4) for v in (hi_h - lo_h)])

    bpy.ops.object.select_all(action="DESELECT")
    body.select_set(True)
    for o in others:
        o.select_set(True)
    bpy.context.view_layer.objects.active = body
    bpy.ops.object.join()
    body.name = NAME

    lo, hi = normalize(body)
    log("MERGED bbox", [round(v, 4) for v in lo], [round(v, 4) for v in hi],
        "verts", len(body.data.vertices),
        "mats", [m.name if m else None for m in body.data.materials])

    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, "user_body_head.blend"))
    glb = os.path.join(OUT, "user_body_head.glb")
    bpy.ops.object.select_all(action="DESELECT")
    body.select_set(True)
    bpy.context.view_layer.objects.active = body
    bpy.ops.export_scene.gltf(filepath=glb, export_format="GLB", use_selection=True,
                              export_apply=True, export_yup=True)
    log("EXPORT", glb, os.path.getsize(glb))


def stage_final():
    """B 路线收尾：把 A-pose 身体做成游戏标准底模——脖子在颌线处切开并封口，
    肩颈过渡抹平，导出 GLB，出四视图与展示图。"""
    reset()
    bpy.ops.wm.open_mainfile(filepath=os.path.join(OUT, "user_body.blend"))
    o = [x for x in bpy.context.scene.objects if x.type == "MESH"][0]
    o.name = "char_base_userv17"

    cut = float(arg("cut", "1.44"))
    me = o.data
    bm = bmesh.new()
    bm.from_mesh(me)
    bm.verts.ensure_lookup_table()
    kill = [v for v in bm.verts if v.co.z > cut]
    bmesh.ops.delete(bm, geom=kill, context="VERTS")
    log("NECK CUT", round(cut, 3), "removed", len(kill))

    # 该 OBJ 没有脖子（顶部是一块平板），沿边界环往上 loft 出一段脖子
    boundary = [e for e in bm.edges if e.is_boundary]
    log("BOUNDARY edges", len(boundary))
    if boundary and arg("neck", "1") == "1":
        steps = int(arg("neck_steps", "5"))
        shrink = float(arg("neck_shrink", "0.74"))
        rise = float(arg("neck_rise", "0.024"))
        for i in range(steps):
            verts = set()
            for e in boundary:
                verts.update(e.verts)
            if not verts:
                break
            cx = sum(v.co.x for v in verts) / len(verts)
            cy = sum(v.co.y for v in verts) / len(verts)
            res = bmesh.ops.extrude_edge_only(bm, edges=boundary)
            new_geom = [g for g in res["geom"] if isinstance(g, bmesh.types.BMVert)]
            for v in new_geom:
                v.co.x = cx + (v.co.x - cx) * shrink
                v.co.y = cy + (v.co.y - cy) * shrink
                v.co.z += rise
            boundary = [e for e in bm.edges if e.is_boundary
                        and all(vv in new_geom for vv in e.verts)]
        verts = set()
        for e in boundary:
            verts.update(e.verts)
        log("NECK lofted rings", steps, "top z", round(max(v.co.z for v in verts), 4) if verts else None,
            "top width", round(max(v.co.x for v in verts) - min(v.co.x for v in verts), 4) if verts else None)

    # 找边界环并封口
    boundary = [e for e in bm.edges if e.is_boundary]
    if boundary:
        try:
            bmesh.ops.holes_fill(bm, edges=boundary, sides=0)
        except Exception as ex:
            log("holes_fill failed", ex)
        boundary = [e for e in bm.edges if e.is_boundary]
        log("BOUNDARY after fill", len(boundary))

    # 颈肩过渡：只平滑 z 1.36~1.46 的顶点，抹掉台阶
    nsm = int(arg("ringsmooth", "6"))
    ring = [v for v in bm.verts if v.co.z > 1.34]
    if ring and nsm > 0:
        for _ in range(nsm):
            bmesh.ops.smooth_vert(bm, verts=ring, factor=0.45,
                                  use_axis_x=True, use_axis_y=True, use_axis_z=True)
        log("RING smoothed verts", len(ring), "iters", nsm)

    for f in bm.faces:
        f.smooth = True
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    bm.to_mesh(me)
    bm.free()
    me.update()

    # 注意：切掉头颈后**不能再 normalize 到 1.70**，否则整个身体会被放大 18.5%
    lo, hi = world_bbox(o)
    log("FINAL bbox", [round(v, 4) for v in lo], [round(v, 4) for v in hi],
        "verts", len(me.vertices), "polys", len(me.polygons),
        "tris", sum(len(p_.vertices) - 2 for p_ in me.polygons))

    base = os.path.join(OUT, "char_base_userv17")
    bpy.ops.wm.save_as_mainfile(filepath=base + ".blend")
    bpy.ops.object.select_all(action="DESELECT")
    o.select_set(True)
    bpy.context.view_layer.objects.active = o
    bpy.ops.export_scene.gltf(filepath=base + ".glb", export_format="GLB",
                              use_selection=True, export_apply=True, export_yup=True)
    log("BLEND", base + ".blend", os.path.getsize(base + ".blend"))
    log("EXPORT", base + ".glb", os.path.getsize(base + ".glb"))

    # 出图：四视图 + 展示图
    setup_render(900, 1100)
    cam = bpy.context.scene.camera
    ctr = (lo + hi) * 0.5
    dim = hi - lo
    sc = bpy.context.scene
    for v in ("front", "q34", "left", "back"):
        ortho = aim_camera(cam, ctr, dim, v, 900, 1100)
        pth = os.path.join(OUT, "base17_%s.png" % v)
        sc.render.filepath = pth
        bpy.ops.render.render(write_still=True)
        log("RENDER", pth, round(ortho, 3))

    sc.render.resolution_x = 1400
    sc.render.resolution_y = 1750
    cam.data.type = "PERSP"
    cam.data.lens = 85.0
    d = VIEWS["q34"].normalized()
    dist = 6.2
    cam.location = ctr + d * dist
    cam.rotation_euler = (-d).to_track_quat("-Z", "Y").to_euler()
    sc.render.filepath = os.path.join(OUT, "base17_hero.png")
    bpy.ops.render.render(write_still=True)
    log("RENDER", sc.render.filepath)


def stage_neckfix():
    """把「原模型的头」按新身体的颈轴重新落位：头/发整体居中 + 底部与颈顶重叠。"""
    src = os.path.join(OUT, arg("src", "char_base_userv17.blend"))
    bpy.ops.wm.open_mainfile(filepath=src)
    meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    assert len(meshes) == 1, meshes
    body = meshes[0]
    body_top0 = world_bbox(body)[1].z  # 削颈前的总高，用作颅顶目标
    # 先把身体颈顶削到 1.60，避免平顶颈柱从头发里冒出来
    cut_z = float(arg("neck_cut", "1.60"))
    me0 = body.data
    bm0 = bmesh.new()
    bm0.from_mesh(me0)
    bm0.verts.ensure_lookup_table()
    kill = [v for v in bm0.verts if v.co.z > cut_z]
    if kill:
        bmesh.ops.delete(bm0, geom=kill, context="VERTS")
    if kill:
        bm0.edges.ensure_lookup_table()
        holes = [e for e in bm0.edges if len(e.link_faces) == 1
                 and (e.verts[0].co.z > cut_z - 0.02 or e.verts[1].co.z > cut_z - 0.02)]
        if holes:
            bmesh.ops.holes_fill(bm0, edges=holes, sides=0)
        log("NECK CUT at", cut_z, "removed", len(kill), "holes_filled", len(holes))
    bm0.to_mesh(me0)
    bm0.free()
    me0.update()

    blo, bhi = world_bbox(body)
    neck_x = body.location.x
    log("BODY", body.name, "top", round(bhi.z, 4), "cx", round(neck_x, 4))

    heads = []
    hglb = arg("head_glb", "")
    names = [hglb] if hglb else ["part_face.glb", "part_hair.glb"]
    for name in names:
        before = set(bpy.data.objects)
        bpy.ops.import_scene.gltf(filepath=os.path.join(OUT, name))
        added = [o for o in bpy.data.objects if o not in before and o.type == "MESH"]
        for o in added:
            _bake(o)
            _matfix(o)
            smooth_all(o)
            heads.append(o)
        log("IMPORT", name, [o.name for o in added])
    assert heads, "no head imported"

    # 颅骨参考区：只取头发里 z>1.45 的部分（长发会垂到 0.735，不能用于定位）
    skull_lo = Vector((1e9, 1e9, 1e9))
    skull_hi = Vector((-1e9, -1e9, -1e9))
    nsk = 0
    for o in heads:
        mw = o.matrix_world
        for v in o.data.vertices:
            w = mw @ v.co
            if w.z <= 1.45:
                continue
            nsk += 1
            for k in range(3):
                skull_lo[k] = min(skull_lo[k], w[k])
                skull_hi[k] = max(skull_hi[k], w[k])
    log("SKULL verts", nsk, [round(v, 4) for v in skull_lo], [round(v, 4) for v in skull_hi])
    assert nsk > 100, "no skull verts above 1.45"

    # 水平定位用「脸」的 bbox（脸是左右对称的前面板），竖直用颅顶
    # 水平定位用「颅盖区」顶点（z > 1.55）的 bbox —— 长发尾巴会把整块 bbox 拉偏
    flo = Vector((1e9, 1e9, 1e9))
    fhi = Vector((-1e9, -1e9, -1e9))
    for o in heads:
        mw = o.matrix_world
        for v in o.data.vertices:
            w = mw @ v.co
            if w.z > 1.55:
                for k in range(3):
                    flo[k] = min(flo[k], w[k])
                    fhi[k] = max(fhi[k], w[k])
    log("SKULLCAP bbox", [round(v, 4) for v in flo], [round(v, 4) for v in fhi])
    hs = float(arg("hscale", "1.10"))
    if abs(hs - 1.0) > 1e-6:
        pivot = Vector(((flo.x + fhi.x) * 0.5, (flo.y + fhi.y) * 0.5, skull_lo.z))
        for o in heads:
            mw = o.matrix_world
            for v in o.data.vertices:
                w = mw @ v.co
                w = pivot + (w - pivot) * hs
                v.co = mw.inverted() @ w
            o.data.update()
        # 缩放后重算颅顶
        skull_hi = Vector((-1e9, -1e9, -1e9))
        for o in heads:
            mw = o.matrix_world
            for v in o.data.vertices:
                w = mw @ v.co
                if w.z > 1.45:
                    skull_hi.z = max(skull_hi.z, w.z)
        log("HEAD scaled", hs, "skull top", round(skull_hi.z, 4))

    drop = float(arg("overlap", "0.0"))
    if arg("keep_x", "1") == "1":
        dx = 0.0  # 保持原模型头部的 x（前方）位置，只调 y/z
    else:
        dx = (neck_x + float(arg("fx", "0.02"))) - (flo.x + fhi.x) * 0.5
    dy = float(arg("dy", "0")) - (flo.y + fhi.y) * 0.5
    chin = arg("chin", "")
    if chin:
        # 按下巴定位：原模型 头高（颅顶-下巴）= 0.263，按缩放换算
        dz = (float(chin) + 0.263 * hs) - skull_hi.z
    else:
        dz = (body_top0 + drop) - skull_hi.z + float(arg("zup", "0"))
    for o in heads:
        o.location.x += dx
        o.location.y += dy
        o.location.z += dz
        _bake(o)
    log("HEAD placed dx", round(dx, 4), "dy", round(dy, 4), "dz", round(dz, 4))

    bpy.ops.object.select_all(action="DESELECT")
    for o in heads + [body]:
        o.select_set(True)
    bpy.context.view_layer.objects.active = body
    bpy.ops.object.join()
    out = bpy.context.view_layer.objects.active
    out.name = "person_body"
    smooth_all(out)
    a2, b2 = world_bbox(out)
    log("MERGED bbox", [round(v, 4) for v in a2], [round(v, 4) for v in b2],
        "verts", len(out.data.vertices), "tris", sum(len(p.vertices) - 2 for p in out.data.polygons))

    blend_out = os.path.join(OUT, arg("out_blend", "user_body_neckfix.blend"))
    bpy.ops.wm.save_as_mainfile(filepath=blend_out)
    bpy.ops.object.select_all(action="DESELECT")
    out.select_set(True)
    bpy.context.view_layer.objects.active = out
    glb_out = os.path.join(OUT, arg("out_glb", "char_base_userv17_head.glb"))
    bpy.ops.export_scene.gltf(filepath=glb_out, export_format="GLB", use_selection=True,
                              export_apply=True, export_yup=True)
    log("BLEND", blend_out, os.path.getsize(blend_out))
    log("EXPORT", glb_out, os.path.getsize(glb_out))


def stage_dress():
    reset()
    bpy.ops.wm.open_mainfile(filepath=os.path.join(OUT, "user_body_head.blend"))
    body = [x for x in bpy.context.scene.objects if x.type == "MESH"][0]
    wear = ("clothes", "skirt", "socks", "boots", "glove", "pouch", "strap", "case")
    added = 0
    for name in wear:
        glb = os.path.join(OUT, "part_%s.glb" % name)
        if not os.path.exists(glb):
            log("MISS", glb)
            continue
        before = set(bpy.context.scene.objects)
        bpy.ops.import_scene.gltf(filepath=glb)
        for o in [x for x in bpy.context.scene.objects if x not in before and x.type == "MESH"]:
            _bake(o)
            _matfix(o)
            for p_ in o.data.polygons:
                p_.use_smooth = True
            added += 1
    log("DRESSED objs", added)
    setup_render(900, 1100)
    render_views(arg("tag", "dress"))


def stage_sculpt():
    reset()
    bpy.ops.wm.open_mainfile(filepath=os.path.join(OUT, "user_body.blend"))
    o = [x for x in bpy.context.scene.objects if x.type == "MESH"][0]

    # ---- 参数 ----
    CROTCH_SRC = float(arg("crotch_src", "0.99"))
    CROTCH_DST = float(arg("crotch_dst", "0.90"))
    H = TARGET_H
    legs_k = CROTCH_DST / CROTCH_SRC
    torso_k = (H - CROTCH_DST) / (H - CROTCH_SRC)

    # 沿高度分带的横向缩放 (z_lo, z_hi, scale_x, scale_y)
    BANDS = [
        (0.00, 0.10, 1.00, 1.00),
        (0.28, 0.46, 1.00, 1.00),
        (0.55, 0.72, 0.98, 1.00),
        (0.75, 0.90, 0.96, 0.98),
        (0.90, 1.02, 0.94, 0.98),   # 胯略收
        (1.05, 1.20, 0.96, 0.96),   # 腰
        (1.22, 1.42, 1.02, 1.02),   # 胸廓
    ]
    BUST = (1.20, 1.40, 0.030)      # z 区间 / 前推量
    FOOT = (0.00, 0.085, 1.18)      # 脚掌加长

    me = o.data
    n = 0
    for v in me.vertices:
        x, y, z = v.co
        # 1) 高度重映射：把胯高从 CROTCH_SRC 改到 CROTCH_DST
        zz = z * legs_k if z <= CROTCH_SRC else CROTCH_DST + (z - CROTCH_SRC) * torso_k
        # 2) 分带横向缩放（带间平滑过渡）
        sx = sy = 1.0
        for lo, hi, kx, ky in BANDS:
            w = _smoothstep(lo - 0.03, lo + 0.03, z) * (1.0 - _smoothstep(hi - 0.03, hi + 0.03, z))
            if w > 0.0:
                sx = 1.0 + (kx - 1.0) * w
                sy = 1.0 + (ky - 1.0) * w
        xx = x * sx
        yy = y * sy
        # 3) 胸部前推（只推前侧 x>0、居中区域）
        bz0, bz1, bamt = BUST
        wb = _smoothstep(bz0 - 0.04, bz0 + 0.04, z) * (1.0 - _smoothstep(bz1 - 0.06, bz1 + 0.02, z))
        if wb > 0.0 and x > 0.0 and abs(y) < 0.17:
            lat = 1.0 - min(1.0, (abs(y) / 0.17) ** 2)
            xx += bamt * wb * lat
        # 4) 脚掌加长
        fz0, fz1, fk = FOOT
        wf = 1.0 - _smoothstep(fz0, fz1, z)
        if wf > 0.0:
            xx = xx * (1.0 + (fk - 1.0) * wf)
        v.co = (xx, yy, zz)
        n += 1
    log("WARPED", n, "verts")

    # 平滑一遍，消掉重映射的折痕
    import bmesh as _bm
    bm = _bm.new()
    bm.from_mesh(me)
    iters = int(arg("smooth", "3"))
    _bm.ops.smooth_vert(bm, verts=bm.verts[:], factor=0.35, use_axis_x=True,
                        use_axis_y=True, use_axis_z=True)
    for _ in range(max(0, iters - 1)):
        _bm.ops.smooth_vert(bm, verts=bm.verts[:], factor=0.25, use_axis_x=True,
                            use_axis_y=True, use_axis_z=True)
    bm.to_mesh(me)
    bm.free()
    me.update()

    lo, hi = normalize(o)
    log("SCULPTED", landmarks(o))
    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, "user_body.blend"))
    glb = os.path.join(OUT, "user_body.glb")
    bpy.ops.object.select_all(action="DESELECT")
    o.select_set(True)
    bpy.context.view_layer.objects.active = o
    bpy.ops.export_scene.gltf(filepath=glb, export_format="GLB", use_selection=True,
                              export_apply=True, export_yup=True)
    log("EXPORT", glb, os.path.getsize(glb))


def stage_compare():
    reset()
    bpy.ops.wm.open_mainfile(filepath=os.path.join(OUT, "user_body.blend"))
    usr = [x for x in bpy.context.scene.objects if x.type == "MESH"][0]
    bpy.ops.import_scene.gltf(filepath=os.path.join(OUT, "char_body_full.glb"))
    refs = [x for x in bpy.context.scene.objects if x.type == "MESH" and x != usr]
    zs = [0.10, 0.30, 0.50, 0.64, 0.80, 0.87, 1.00, 1.10, 1.20, 1.28, 1.35, 1.42, 1.50, 1.60, 1.66]
    u = band_widths(usr, zs)
    log("USER", u)
    for r in refs:
        log("REF", r.name, band_widths(r, zs))
    lo, hi = world_bbox(usr)
    log("USER_bbox", [round(v, 3) for v in lo], [round(v, 3) for v in hi])


def stage_align():
    reset()
    bpy.ops.wm.open_mainfile(filepath=os.path.join(OUT, "user_body.blend"))
    o = [x for x in bpy.context.scene.objects if x.type == "MESH"][0]
    log("BEFORE", landmarks(o))
    # 该 OBJ 的宽度在 X、厚度在 Y -> 正面朝 Y；绕 Z 转 -90° 让正面朝 +X
    bpy.ops.object.select_all(action="DESELECT")
    o.select_set(True)
    bpy.context.view_layer.objects.active = o
    from mathutils import Matrix
    rz = Matrix.Rotation(math.radians(float(arg("rot", "-90"))), 4, "Z")
    o.matrix_world = rz @ o.matrix_world
    bpy.ops.object.transform_apply(location=False, rotation=True, scale=False)
    lo, hi = normalize(o)
    log("AFTER", landmarks(o))
    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, "user_body.blend"))
    glb = os.path.join(OUT, "user_body.glb")
    bpy.ops.object.select_all(action="DESELECT")
    o.select_set(True)
    bpy.context.view_layer.objects.active = o
    bpy.ops.export_scene.gltf(filepath=glb, export_format="GLB", use_selection=True,
                              export_apply=True, export_yup=True)
    log("EXPORT", glb, os.path.getsize(glb))


def stage_build():
    reset()
    objs = import_obj()
    o = merge(objs)
    log("MERGED verts", len(o.data.vertices), "polys", len(o.data.polygons),
        "tris", sum(len(p.vertices) - 2 for p in o.data.polygons))
    log("UV layers", [u.name for u in o.data.uv_layers])
    lo, hi = normalize(o)
    make_skin(o)
    smooth_all(o)

    bm = bmesh.new()
    bm.from_mesh(o.data)
    nonmanifold = sum(1 for e in bm.edges if not e.is_manifold)
    loose = sum(1 for v in bm.verts if not v.link_edges)
    bm.free()
    log("TOPO non_manifold_edges", nonmanifold, "loose_verts", loose)

    # 把导入器设置的轴转换旋转烘进数据，避免后续 align 覆盖 rotation_euler 时丢失
    bpy.ops.object.select_all(action="DESELECT")
    o.select_set(True)
    bpy.context.view_layer.objects.active = o
    bpy.ops.object.transform_apply(location=False, rotation=True, scale=True)

    blend = os.path.join(OUT, "user_body.blend")
    bpy.ops.wm.save_as_mainfile(filepath=blend)
    glb = os.path.join(OUT, "user_body.glb")
    bpy.ops.object.select_all(action="DESELECT")
    o.select_set(True)
    bpy.context.view_layer.objects.active = o
    bpy.ops.export_scene.gltf(filepath=glb, export_format="GLB", use_selection=True,
                              export_apply=True, export_yup=True)
    log("BLEND", blend, os.path.getsize(blend))
    log("EXPORT", glb, os.path.getsize(glb))


def stage_render():
    reset()
    src = arg("src", "user_body.blend")
    bpy.ops.wm.open_mainfile(filepath=os.path.join(OUT, src))
    setup_render(900, 1100)
    render_views(arg("tag", "v17"))


def main():
    stage = arg("stage", "all")
    if stage in ("neckfix",):
        stage_neckfix()
    if stage in ("final",):
        stage_final()
        log("DONE")
        return
    if stage in ("dress",):
        stage_dress()
        log("DONE")
        return
    if stage in ("head",):
        stage_head()
        log("DONE")
        return
    if stage in ("sculpt",):
        stage_sculpt()
        log("DONE")
        return
    if stage in ("compare",):
        stage_compare()
        log("DONE")
        return
    if stage in ("align",):
        stage_align()
        log("DONE")
        return
    if stage in ("build", "all"):
        stage_build()
    if stage in ("render", "all"):
        stage_render()
    log("DONE")


main()
