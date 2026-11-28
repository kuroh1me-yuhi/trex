# -*- coding: utf-8 -*-
"""从「生成出来的原模型」里取头：平面切 + 整岛保留长发 + 封颈口。

来源：Art/TripoAssets/S39/deliver/char_v1_full.blend（与 char_pbr.decoded 几何完全一致，
1,887,310 面；只是做了归一化与朝向，没有任何拓扑改动）。

做法：
  1. 按连通岛统计 bbox / 面数；
  2. 跨过切面的岛（a.z < CUT < b.z）：删掉切面以下的面 —— 得到干净的上半；
  3. 完全在切面下的岛：只保留「长发」类（岛顶 > 0.65、岛心离头心 xy < 0.32、面数 > 1500）；
  4. 剔掉举在头旁的手（岛心 y > 0.10 且岛底 z > 1.50）；
  5. 只在切面附近封口（避免大 n-gon 盖住脸）。
"""
import bpy
import bmesh
import json
import os
import sys
from mathutils import Vector

SRC = r"E:\gameset\Art\TripoAssets\S39\deliver\char_v1_full.blend"
OUT = r"E:\gameset\Art\TripoAssets\S39\parts"
HEAD_C = Vector((0.240, -0.040, 1.552))
HEAD_R = 0.42
CUT = 1.42
TAIL_MIN_TOP = 0.65
TAIL_XY = 0.32
TAIL_MIN_FACES = 1500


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


def world_bbox(o):
    mw = o.matrix_world
    lo = Vector((1e9, 1e9, 1e9))
    hi = Vector((-1e9, -1e9, -1e9))
    for v in o.data.vertices:
        w = mw @ v.co
        for i in range(3):
            lo[i] = min(lo[i], w[i])
            hi[i] = max(hi[i], w[i])
    return lo, hi


def island_ids(bm):
    seen = [False] * len(bm.verts)
    isl_of = [-1] * len(bm.verts)
    n = 0
    for v in bm.verts:
        if seen[v.index]:
            continue
        stack = [v]
        seen[v.index] = True
        while stack:
            cur = stack.pop()
            isl_of[cur.index] = n
            for e in cur.link_edges:
                ov = e.other_vert(cur)
                if not seen[ov.index]:
                    seen[ov.index] = True
                    stack.append(ov)
        n += 1
    return isl_of, n


def extract():
    cut_z = float(arg("cut", str(CUT)))
    bpy.ops.wm.open_mainfile(filepath=os.path.join(OUT, arg("src_blend", "")) if arg("src_blend", "") else SRC)
    meshes = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    assert len(meshes) == 1, [o.name for o in meshes]
    o = meshes[0]
    mw = o.matrix_world
    me = o.data
    log("SRC", o.name, "verts", len(me.vertices), "tris", sum(len(p.vertices) - 2 for p in me.polygons))

    # 语义表：岛号 -> 组名（只用作标签，几何全部来自原模型）
    grp_of = {}
    mf = os.path.join(OUT, "part_manifest.json")
    if os.path.exists(mf):
        import io as _io
        man = json.load(_io.open(mf, encoding="utf-8"))
        man_isl = []
        for g in man["groups"]:
            for it in g["islands"]:
                man_isl.append((Vector(it["ctr"]), g["name"]))
    log("MANIFEST islands", len(man_isl))

    bm = bmesh.new()
    bm.from_mesh(me)
    bm.verts.ensure_lookup_table()
    bm.faces.ensure_lookup_table()
    isl_of, n_isl = island_ids(bm)
    log("ISLANDS", n_isl)

    lo, hi, nf = {}, {}, {}
    for f in bm.faces:
        i = isl_of[f.verts[0].index]
        nf[i] = nf.get(i, 0) + 1
        for vt in f.verts:
            w = mw @ vt.co
            if i not in lo:
                lo[i] = Vector(w)
                hi[i] = Vector(w)
            else:
                for j in range(3):
                    lo[i][j] = min(lo[i][j], w[j])
                    hi[i][j] = max(hi[i][j], w[j])

    def dist_box(p, a, b):
        d = 0.0
        for k in range(3):
            v = 0.0
            if p[k] < a[k]:
                v = a[k] - p[k]
            elif p[k] > b[k]:
                v = p[k] - b[k]
            d += v * v
        return d ** 0.5

    # 用「岛质心最近」把 manifest 的组名对上（manifest 的 isl 编号与本脚本的并查集编号不是一套）
    for i in range(n_isl):
        if i not in lo:
            continue
        a, b = lo[i], hi[i]
        c = (a + b) * 0.5
        best, bn = 1e9, None
        for mc, name in man_isl:
            d = (mc - c).length
            if d < best:
                best, bn = d, name
        if best < 0.05:
            grp_of[i] = bn
    log("GROUP_MATCH", len(grp_of), "max_dist_ok")

    def xy_d(cx, cy):
        return ((cx - HEAD_C.x) ** 2 + (cy - HEAD_C.y) ** 2) ** 0.5

    drop_face = []      # 要删的面
    stat = {"cut_islands": 0, "tail_keep": 0, "hand_drop": 0, "below_drop": 0, "upper_keep": 0}
    for i in range(n_isl):
        if i not in lo:
            continue
        a, b = lo[i], hi[i]
        cx = (a.x + b.x) * 0.5
        cy = (a.y + b.y) * 0.5
        grp = grp_of.get(i, "?")
        # 长发整条保留：manifest 标为 hair、且这一条跨过切面往下挂很长的岛
        if grp == "hair" and b.z > 1.05 and a.z < cut_z - 0.02:
            stat["tail_keep"] += 1
            continue
        if a.z >= cut_z:
            far = xy_d(cx, cy) > float(arg("up_xy", "0.155"))
            if (cy > 0.10 and a.z > 1.50) or far:
                stat["hand_drop"] += 1
                drop_face.extend(f for f in bm.faces if isl_of[f.verts[0].index] == i)
            else:
                stat["upper_keep"] += 1
            continue
        if b.z <= cut_z:
            stat["below_drop"] += 1
            drop_face.extend(f for f in bm.faces if isl_of[f.verts[0].index] == i)
            continue
        if xy_d(cx, cy) > float(arg("cut_xy", "0.20")):
            stat["cut_islands"] += 1
            drop_face.extend(f for f in bm.faces if isl_of[f.verts[0].index] == i)
            continue
        stat["cut_islands"] += 1
        drop_below = []
        for f in bm.faces:
            if isl_of[f.verts[0].index] != i:
                continue
            if (mw @ f.calc_center_median()).z < cut_z:
                drop_below.append(f)
        drop_face.extend(drop_below)

    log("STAT", stat, "drop_faces", len(drop_face))
    if drop_face:
        bmesh.ops.delete(bm, geom=list(set(drop_face)), context="FACES")

    # 只在切面附近封口
    bm.edges.ensure_lookup_table()
    ring = [e for e in bm.edges if len(e.link_faces) == 1
            and abs(((mw @ e.verts[0].co).z + (mw @ e.verts[1].co).z) * 0.5 - cut_z) < 0.05]
    if ring:
        bmesh.ops.holes_fill(bm, edges=ring, sides=0)
    log("RING_FILLED", len(ring))

    bm.to_mesh(me)
    bm.free()
    me.update()
    bpy.ops.object.select_all(action="DESELECT")
    o.select_set(True)
    bpy.context.view_layer.objects.active = o
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.mesh.delete_loose()
    bpy.ops.object.mode_set(mode="OBJECT")
    o.name = "head_orig"
    for p in o.data.polygons:
        p.use_smooth = True

    a2, b2 = world_bbox(o)
    log("HEAD bbox", [round(v, 4) for v in a2], [round(v, 4) for v in b2],
        "verts", len(o.data.vertices),
        "tris", sum(len(p.vertices) - 2 for p in o.data.polygons))
    blend_out = os.path.join(OUT, "head_orig.blend")
    bpy.ops.wm.save_as_mainfile(filepath=blend_out)
    glb_out = os.path.join(OUT, "head_orig.glb")
    bpy.ops.export_scene.gltf(filepath=glb_out, export_format="GLB", use_selection=True,
                              export_apply=True, export_yup=True)
    log("BLEND", blend_out, os.path.getsize(blend_out))
    log("EXPORT", glb_out, os.path.getsize(glb_out))


def render():
    src = os.path.join(OUT, arg("src", "head_orig.blend"))
    bpy.ops.wm.open_mainfile(filepath=src)
    o = [ob for ob in bpy.context.scene.objects if ob.type == "MESH"][0]
    for p in o.data.polygons:
        p.use_smooth = True
    sc = bpy.context.scene
    sc.render.engine = "BLENDER_EEVEE_NEXT"
    sc.view_settings.view_transform = "AgX"
    try:
        sc.view_settings.look = "AgX - Medium High Contrast"
    except Exception:
        pass
    sc.view_settings.exposure = -0.35
    w = bpy.data.worlds.new("W")
    sc.world = w
    w.use_nodes = True
    bg = w.node_tree.nodes["Background"]
    bg.inputs[0].default_value = (0.62, 0.63, 0.66, 1.0)
    bg.inputs[1].default_value = 1.0
    for nm, loc, en, sz in (("key", (3.2, -2.6, 3.4), 90, 3.5),
                            ("fill", (-3.4, -2.2, 1.5), 34, 5.0),
                            ("rim", (-1.3, 3.4, 2.8), 60, 3.5)):
        ld = bpy.data.lights.new(nm, "AREA")
        ld.energy = en
        ld.size = sz
        ob = bpy.data.objects.new(nm, ld)
        ob.location = loc
        sc.collection.objects.link(ob)
        ob.rotation_euler = (Vector((0, 0, 0)) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
    lo, hi = world_bbox(o)
    ctr = (lo + hi) * 0.5
    cd = bpy.data.cameras.new("cam")
    cam = bpy.data.objects.new("cam", cd)
    sc.collection.objects.link(cam)
    sc.camera = cam
    cd.type = "ORTHO"
    W, H = 900, 1100
    sc.render.resolution_x = W
    sc.render.resolution_y = H
    sc.render.image_settings.file_format = "PNG"
    for name, d in (("front", Vector((1, 0, 0.06))), ("q34", Vector((0.80, -0.62, 0.10))),
                    ("left", Vector((0, -1, 0.06))), ("back", Vector((-1, 0, 0.06)))):
        d = d.normalized()
        cam.location = ctr + d * 6.0
        cam.rotation_euler = (ctr - cam.location).to_track_quat("-Z", "Y").to_euler()
        rot = cam.rotation_euler.to_matrix()
        right = rot @ Vector((1, 0, 0))
        up = rot @ Vector((0, 1, 0))
        pts = [Vector((x, y, z)) for x in (lo.x, hi.x) for y in (lo.y, hi.y) for z in (lo.z, hi.z)]
        hw = max(abs((p - ctr).dot(right)) for p in pts) * 2
        hh = max(abs((p - ctr).dot(up)) for p in pts) * 2
        cd.ortho_scale = max(hw, hh * W / H, 1e-3) * 1.12
        fp = os.path.join(OUT, "headorig_%s.png" % name)
        sc.render.filepath = fp
        bpy.ops.render.render(write_still=True)
        log("RENDER", fp)


def main():
    st = arg("stage", "extract")
    if st == "extract":
        extract()
    elif st == "render":
        render()
    log("DONE")


main()
