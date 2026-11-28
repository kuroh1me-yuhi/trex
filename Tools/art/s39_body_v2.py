# -*- coding: utf-8 -*-
"""S39j v12：在"穿好衣服的角色"骨架坐标系里重建一具完整人体。

问题
----
源模型 `char_full_parts.glb` 是**穿着衣服**的角色：外套/裙/袜/靴/手套盖住的
躯干、手、脚**没有皮肤几何**。已确认存在的皮肤只有 `face`、`legs`（但没有右小腿
——右腿 z 0.144~0.502 全靠高筒袜盖住）、`arm_skin`（几片碎壳）。

做法（不是把衣物内缩——那条路已证明只会得到一堆重叠布片）
--------------------------------------------------------
1. `measure()` 从 `parts/s39j_measure.json`（由 `_s39j_probe.py` 生成）读取
   `face`/`glove` 的岛包围盒，得到头、双手的位置；关节锚点由岛的 bbox 表核对后
   固化在本文件 `defaults()` 里（髋、踝、脚掌、肩、肘、腕）。
2. 用 loft / catmull 管 / 椭球拼出"原始块体"：13 层椭圆放样的躯干（含收腰、
   胸、胯），双乳椭球，三角肌椭球，关节处的球体接头（保证 remesh 后是一个壳），
   双臂（肩→肘→腕 + 掌块），双腿（大腿锥 + 小腿渐变 + 踝柱 + 脚掌），脖子、
   头颅、下颌。
3. `solidify()`：**voxel remesh 0.005** 把重叠块体熔成一个连续有机体 → Smooth
   (0.5×8) → Decimate 0.45 → shade_smooth。这是关键，避免了 Skin 修改器的方块
   关节和 metaball 的分裂。
4. `prune_far()` 按岛（不是按顶点）剔除 `legs`/`arm_skin` 里贴到躯干上的碎壳。
5. 合并 `face`/`hair`/`legs`/`arm_skin`（保留原贴图材质），新造部分用肤色
   Principled（基色 0.780/0.575/0.492，粗糙度 0.56）。
6. `poke_report()` 用**顶点自身法线**向两侧投射射线判断"皮肤是否在布料外侧"，
   逐件统计穿出顶点数（见下方自检）。
7. 出图用 **Workbench + TEXTURE**（EEVEE 读不到 Tripo 的 BaseColor，会全黑），
   5 张图 + 导出 GLB + 保存 .blend。

自检
----
    blender -b --factory-startup --python Tools/art/s39_body_v2.py -- --stage body
    blender -b --factory-startup --python Tools/art/s39_body_v2.py -- --stage body --slimx 0.86

产物（都在 `parts/`）：`char_body_full.glb`、`person_body.blend`、
`bodyv2_naked_{front,q34,left}.png`、`bodyv2_dressed_{front,q34}.png`。
"""
import bpy
import bmesh
import json
import math
import os
import sys
from mathutils import Vector

PARTS = r"E:\gameset\Art\TripoAssets\S39\parts"
SRC = os.path.join(PARTS, "char_full_parts.glb")
MEAS = os.path.join(PARTS, "s39j_measure.json")
SKIN_RGB = (0.780, 0.575, 0.492)
SKIN_ROUGH = 0.56

ARGV = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def arg(key, default):
    if "--" + key in ARGV:
        i = ARGV.index("--" + key)
        if i + 1 < len(ARGV):
            return type(default)(ARGV[i + 1])
    return default


def log(*a):
    print("DSH:", *a, flush=True)


def V(x, y, z):
    return Vector((x, y, z))


# ================================================== 量测：从源网格取头/手位置
A = {}


def defaults():
    A.clear()
    A.update(dict(
        HEAD_C=V(0.190, -0.035, 1.578), HEAD_R=(0.080, 0.078, 0.098),
        JAW_C=V(0.205, -0.035, 1.489), JAW_R=(0.060, 0.058, 0.038),
        NECK=(V(0.187, 0.012, 1.372), V(0.190, -0.018, 1.452), V(0.190, -0.030, 1.505)),
        NECK_R=(0.061, 0.053, 0.050),
        SHL=V(0.180, 0.150, 1.345), ELL=V(0.245, 0.330, 1.205),
        WRL=V(0.210, 0.243, 1.485), HDL=V(0.215, 0.208, 1.575),
        SHR=V(0.180, -0.100, 1.350), ELR=V(0.105, -0.330, 1.215),
        WRR=V(0.163, -0.160, 1.115), HDR=V(0.164, -0.145, 1.070),
        HIPL=V(0.300, 0.200, 0.870), HIPR=V(0.100, 0.120, 0.865),
        ANKL=V(0.340, 0.200, 0.205), FOOTL=(V(0.292, 0.198, 0.092), V(0.466, 0.198, 0.082)),
        ANKR=V(-0.100, 0.030, 0.240), FOOTR=(V(-0.178, 0.020, 0.072), V(-0.052, 0.020, 0.052)),
    ))


def measure():
    """Legacy note (encoding round-trip lost this text)."""
    defaults()
    try:
        with open(MEAS, "r", encoding="utf-8") as f:
            J = json.load(f)
    except Exception as e:
        log("MEASURE miss (%s) -> fallback constants" % e)
        return

    def isl(g):
        return J.get(g, {}).get("islands", []) or []

    def c_of(d):
        return V(*[float(x) for x in d["c"]])

    def bb_of(d):
        b = [float(x) for x in d["bb"]]
        return V(b[0], b[1], b[2]), V(b[3], b[4], b[5])

    # ---- face ?bbox bbox
    fc = isl("face")
    if fc:
        los = [bb_of(d)[0] for d in fc]
        his = [bb_of(d)[1] for d in fc]
        lo = V(min(p.x for p in los), min(p.y for p in los), min(p.z for p in los))
        hi = V(max(p.x for p in his), max(p.y for p in his), max(p.z for p in his))
        cy = (lo.y + hi.y) * 0.5
        # face  -X ?face ?z
        A["HEAD_C"] = V(hi.x - 0.090, cy, (lo.z + hi.z) * 0.5)
        A["HEAD_R"] = (0.080, max(0.078, (hi.y - lo.y) * 0.5),
                       max(0.100, (hi.z - lo.z) * 0.5))
        A["JAW_C"] = V(hi.x - 0.075, cy, lo.z + 0.028)
        A["JAW_R"] = (0.060, max(0.052, (hi.y - lo.y) * 0.30), 0.038)
        log("MEAS head c=%s r=(%.3f,%.3f,%.3f) chin=%.3f" %
            (_f(A["HEAD_C"]), A["HEAD_R"][0], A["HEAD_R"][1], A["HEAD_R"][2], lo.z))

    # ---- glove  y ?
    gl = sorted(isl("glove"), key=lambda d: -d["n"])
    left = [d for d in gl if c_of(d).y > 0.05]
    right = [d for d in gl if -0.30 < c_of(d).y < -0.05]
    if left:
        A["HDL"] = c_of(left[0])
        log("MEAS hand_l", _f(A["HDL"]), "n=", left[0]["n"])
    if right:
        A["HDR"] = c_of(right[0])
        log("MEAS hand_r", _f(A["HDR"]), "n=", right[0]["n"])

    # ---- ?/ ?docstring  bbox ?    # boots  y?0.39 0.5~0.68
    # legs ?z ?
    A.update(dict(
        HIPL=V(0.300, 0.200, 0.870), HIPR=V(0.100, 0.120, 0.865),
        ANKL=V(0.340, 0.200, 0.205),
        FOOTL=(V(0.292, 0.198, 0.092), V(0.466, 0.198, 0.082)),
        ANKR=V(-0.100, 0.030, 0.240),
        FOOTR=(V(-0.178, 0.020, 0.072), V(-0.052, 0.020, 0.052)),
    ))
    log("MEAS hips", _f(A["HIPR"]), _f(A["HIPL"]),
        "sep=%.3f" % (A["HIPL"] - A["HIPR"]).length)
    log("MEAS foot_r", _f(A["ANKR"]), _f(A["FOOTR"][0]), _f(A["FOOTR"][1]))
    log("MEAS foot_l", _f(A["ANKL"]), _f(A["FOOTL"][0]), _f(A["FOOTL"][1]))

    # ---- ?clothes ?z 0.85 ?
    A["_ok"] = True
    log("MEAS done")


def _f(v):
    return "(%.3f,%.3f,%.3f)" % (v.x, v.y, v.z)


# ===========================================================================
def catmull(pts, n):
    p = [pts[0]] + list(pts) + [pts[-1]]
    out = []
    segs = len(pts) - 1
    for i in range(n):
        t = i / float(n - 1) * segs
        k = min(int(t), segs - 1)
        f = t - k
        p0, p1, p2, p3 = p[k], p[k + 1], p[k + 2], p[k + 3]
        out.append(0.5 * ((2 * p1) + (-p0 + p2) * f +
                          (2 * p0 - 5 * p1 + 4 * p2 - p3) * f * f +
                          (-p0 + 3 * p1 - 3 * p2 + p3) * f * f * f))
    return out


def frames(pts):
    n = len(pts)
    tans = []
    for i in range(n):
        if i == 0:
            t = pts[1] - pts[0]
        elif i == n - 1:
            t = pts[-1] - pts[-2]
        else:
            t = pts[i + 1] - pts[i - 1]
        tans.append(t.normalized())
    ref = Vector((1.0, 0.0, 0.0))
    if abs(tans[0].dot(ref)) > 0.9:
        ref = Vector((0.0, 1.0, 0.0))
    u = (ref - tans[0] * tans[0].dot(ref)).normalized()
    us = [u]
    for i in range(1, n):
        q = tans[i - 1].rotation_difference(tans[i])
        u = q @ us[-1]
        u = (u - tans[i] * tans[i].dot(u)).normalized()
        us.append(u)
    vs = [tans[i].cross(us[i]).normalized() for i in range(n)]
    return us, vs


def add_ring(bm, c, u, v, ru, rv, n):
    return [bm.verts.new(c + u * (ru * math.cos(2 * math.pi * k / n)) +
                         v * (rv * math.sin(2 * math.pi * k / n))) for k in range(n)]


def bridge(bm, a, b):
    n = len(a)
    for k in range(n):
        k2 = (k + 1) % n
        bm.faces.new((a[k], a[k2], b[k2], b[k]))


def tube(bm, pts, radii, n=10, cap0=True, cap1=True):
    us, vs = frames(pts)
    rings = []
    for i, p in enumerate(pts):
        r = radii[i]
        ru, rv = (r, r) if not isinstance(r, (tuple, list)) else r
        rings.append(add_ring(bm, p, us[i], vs[i], ru, rv, n))
    for i in range(len(rings) - 1):
        bridge(bm, rings[i], rings[i + 1])
    if cap0:
        bm.faces.new(list(reversed(rings[0])))
    if cap1:
        bm.faces.new(rings[-1])
    return rings


def loft_vertical(bm, levels, n=16):
    rings = []
    for (z, cx, cy, rx, ry) in levels:
        rings.append(add_ring(bm, V(cx, cy, z), Vector((1, 0, 0)), Vector((0, 1, 0)), rx, ry, n))
    for i in range(len(rings) - 1):
        bridge(bm, rings[i], rings[i + 1])
    bm.faces.new(list(reversed(rings[0])))
    bm.faces.new(rings[-1])
    return rings


def ellipsoid(bm, c, r, seg=18, ring=12):
    rows = []
    for i in range(1, ring):
        phi = math.pi * i / ring
        z = math.cos(phi) * r[2]
        s = math.sin(phi)
        row = []
        for k in range(seg):
            a = 2 * math.pi * k / seg
            row.append(bm.verts.new(c + Vector((math.cos(a) * s * r[0],
                                                math.sin(a) * s * r[1], z))))
        rows.append(row)
    top = bm.verts.new(c + Vector((0, 0, r[2])))
    bot = bm.verts.new(c + Vector((0, 0, -r[2])))
    for i in range(len(rows) - 1):
        bridge(bm, rows[i], rows[i + 1])
    for k in range(seg):
        k2 = (k + 1) % seg
        bm.faces.new((top, rows[0][k2], rows[0][k]))
        bm.faces.new((bot, rows[-1][k], rows[-1][k2]))


def add_hand(bm, c, d, u, v, half_len, w, t, seg=12, rows_n=9):
    rows = []
    for i in range(1, rows_n + 1):
        phi = math.pi * i / (rows_n + 1)
        z = math.cos(phi)
        s = math.sin(phi)
        row = []
        for k in range(seg):
            a = 2 * math.pi * k / seg
            row.append(bm.verts.new(c + d * (z * half_len) +
                                    u * (math.cos(a) * s * w) +
                                    v * (math.sin(a) * s * t)))
        rows.append(row)
    top = bm.verts.new(c + d * half_len)
    bot = bm.verts.new(c - d * half_len)
    for i in range(len(rows) - 1):
        bridge(bm, rows[i], rows[i + 1])
    for k in range(seg):
        k2 = (k + 1) % seg
        bm.faces.new((top, rows[0][k2], rows[0][k]))
        bm.faces.new((bot, rows[-1][k], rows[-1][k2]))


# ===========================================================================
def base_name(n):
    for s in (".001", ".002", ".003", ".004"):
        if n.endswith(s):
            n = n[: -len(s)]
    return n[5:] if n.startswith("part_") else n


def load_parts():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=SRC)
    objs = {}
    for o in list(bpy.context.scene.objects):
        if o.type != "MESH":
            continue
        if not o.matrix_world.is_identity:
            o.data.transform(o.matrix_world)
            o.matrix_world.identity()
        objs[base_name(o.name)] = o
    log("LOADED", len(objs))
    return objs


def skin_material():
    m = bpy.data.materials.new("BodySkin")
    m.use_nodes = True
    b = m.node_tree.nodes.get("Principled BSDF")
    b.inputs["Base Color"].default_value = (*SKIN_RGB, 1.0)
    b.inputs["Roughness"].default_value = SKIN_ROUGH
    for key in ("Specular IOR Level", "Specular"):
        if key in b.inputs:
            b.inputs[key].default_value = 0.35
            break
    m.diffuse_color = (*SKIN_RGB, 1.0)
    m.roughness = SKIN_ROUGH
    return m


# ===========================================================================
def build_raw(bore, slim_x=0.90):
    HEAD_C, HEAD_R = A["HEAD_C"], A["HEAD_R"]
    bm = bmesh.new()

    # ---- ?3 ?loft?/  /  / ?
    TORSO = [
        (0.780, 0.200, 0.170, 0.052, 0.062),
        (0.820, 0.200, 0.162, 0.070, 0.092),
        (0.870, 0.200, 0.152, 0.092, 0.118),
        (0.925, 0.200, 0.140, 0.090, 0.116),
        (0.990, 0.196, 0.120, 0.078, 0.102),
        (1.060, 0.190, 0.098, 0.073, 0.092),
        (1.130, 0.185, 0.078, 0.077, 0.098),
        (1.195, 0.178, 0.062, 0.076, 0.106),
        (1.255, 0.172, 0.050, 0.079, 0.117),
        (1.310, 0.172, 0.040, 0.080, 0.129),
        (1.350, 0.180, 0.030, 0.082, 0.138),
        (1.392, 0.185, 0.014, 0.071, 0.108),
        (1.425, 0.188, 0.004, 0.058, 0.078),
    ]
    # x SLIM_X clothes
    # ?
    TORSO = [(z, cx, cy, rx * slim_x, ry) for (z, cx, cy, rx, ry) in TORSO]
    loft_vertical(bm, TORSO, 16)

    # ?loft
    # ???
    for sy in (1, -1):
        ellipsoid(bm, V(0.172, 0.050, 1.255) + V(0.040, sy * 0.052, 0.012),
                  (0.046, 0.048, 0.046), 14, 10)
    for S in (A["SHL"], A["SHR"]):
        ellipsoid(bm, V(S.x, S.y - math.copysign(0.030, S.y - 0.03), S.z),
                  (0.058, 0.062, 0.066), 14, 10)
    #  remesh
    for p, r in ((A["ELL"], 0.040), (A["ELR"], 0.040),
                 (A["WRL"], 0.030), (A["WRR"], 0.030),
                 (A["HIPL"], 0.086), (A["HIPR"], 0.086),
                 (A["ANKL"], 0.042), (A["ANKR"], 0.042),
                 (A["NECK"][0], 0.060)):
        ellipsoid(bm, p, (r, r, r), 12, 8)

    # ----
    ARM_R = [0.052, 0.047, 0.042, 0.036, 0.034, 0.038, 0.032, 0.026]
    for S, E, W, H in ((A["SHL"], A["ELL"], A["WRL"], A["HDL"]),
                       (A["SHR"], A["ELR"], A["WRR"], A["HDR"])):
        d = (H - W)
        d = d.normalized() if d.length > 1e-6 else Vector((0, 0, 1))
        path = catmull([S, E, W, W + d * 0.030], 16)
        rr = []
        for i in range(16):
            k = i / 15.0 * (len(ARM_R) - 1)
            i0 = min(int(k), len(ARM_R) - 2)
            fr = k - i0
            rr.append((ARM_R[i0] * (1 - fr) + ARM_R[i0 + 1] * fr) * bore)
        tube(bm, path, rr, 10)
        hc = W + d * 0.034
        u = Vector((0, 0, 1)).cross(d)
        if u.length < 1e-4:
            u = Vector((0, 1, 0))
        u.normalize()
        v = d.cross(u).normalized()
        # ?=
        add_hand(bm, hc, d, u, v, 0.042 * bore, 0.034 * bore, 0.014 * bore)

    # ----  + ?+
    NECK, NECK_R = A["NECK"], A["NECK_R"]
    tube(bm, catmull(list(NECK), 5),
         [NECK_R[0], NECK_R[0], NECK_R[1], NECK_R[2], NECK_R[2]], 12)
    ellipsoid(bm, HEAD_C, HEAD_R, 18, 12)
    ellipsoid(bm, A["JAW_C"], A["JAW_R"], 16, 10)

    # ----  r=0.020 legs
    #      ?"?
    for hip, mid_pt in ((A["HIPL"], V(0.318, 0.200, 0.755)),
                        (A["HIPR"], V(0.120, 0.135, 0.755))):
        end = V(mid_pt.x, mid_pt.y, 0.690)
        pts = catmull([hip, mid_pt, end], 8)
        rr = [0.084, 0.079, 0.070, 0.058, 0.045, 0.034, 0.026, 0.020]
        tube(bm, pts, [r * bore for r in rr], 12)

    # ----  legs ?z 0.105?***
    #       0.14~0.45
    #      ?    #      ??
    #      ?
    for kne, calf, ank, prof in (
            (V(0.325, 0.200, 0.640), V(0.332, 0.200, 0.380), A["ANKL"],
             [0.030, 0.043, 0.050, 0.047, 0.042, 0.036, 0.030, 0.027, 0.025]),
            (V(0.115, 0.100, 0.660), V(0.010, 0.060, 0.390), A["ANKR"],
             [0.030, 0.046, 0.055, 0.050, 0.044, 0.038, 0.033, 0.029, 0.027])):
        pts = catmull([kne, calf, ank], 9)
        tube(bm, pts, [r * bore for r in prof], 12)

    # ----  +  y-z=+Z =+Y
    # 脚掌截面用固定轴：环平面 y-z、竖直 +Z、横向 +Y（避免 frames() 拧转）
        uz, uy = V(0, 0, 1), V(0, 1, 0)
    for ank, (heel, toe) in ((A["ANKL"], A["FOOTL"]), (A["ANKR"], A["FOOTR"])):
        tube(bm, [ank, V(ank.x, ank.y, heel.z + 0.020)],
             [0.029 * bore, 0.027 * bore], 12)
        mid = heel.lerp(toe, 0.42)
        mid.z -= 0.004
        path = catmull([heel, mid, toe], 9)
        rings = []
        for i, p in enumerate(path):
            f = i / 8.0
            # 截面高度：越靠脚尖越扁
            hgt = 0.040 - 0.019 * f * f
            wid = 0.030 + 0.014 * math.sin(math.pi * min(1.0, 0.35 + f))
            rings.append(add_ring(bm, p, uz, uy, hgt * bore, wid * bore, 12))
        for i in range(len(rings) - 1):
            bridge(bm, rings[i], rings[i + 1])
        bm.faces.new(list(reversed(rings[0])))
        bm.faces.new(rings[-1])
    return bm


def solidify(obj, voxel, smooth_it, smooth_f, decim):
    me = obj.data
    me.remesh_voxel_size = voxel
    me.remesh_voxel_adaptivity = 0.0
    bpy.context.view_layer.objects.active = obj
    bpy.ops.object.voxel_remesh()
    log("REMESH", len(obj.data.vertices), "v")
    md = obj.modifiers.new("sm", "SMOOTH")
    md.factor = smooth_f
    md.iterations = smooth_it
    bpy.ops.object.modifier_apply(modifier=md.name)
    if decim < 0.999:
        md = obj.modifiers.new("dec", "DECIMATE")
        md.decimate_type = "COLLAPSE"
        md.ratio = decim
        md.use_collapse_triangulate = True
        bpy.ops.object.modifier_apply(modifier=md.name)
    bpy.ops.object.shade_smooth()
    me.update()
    log("POST", len(obj.data.vertices), "v", len(obj.data.polygons), "f")


def connected_components(obj):
    me = obj.data
    n = len(me.vertices)
    parent = list(range(n))

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    for e in me.edges:
        a, b = find(e.vertices[0]), find(e.vertices[1])
        if a != b:
            parent[a] = b
    from collections import Counter
    c = Counter(find(i) for i in range(n))
    sizes = sorted(c.values(), reverse=True)
    zs = {}
    for i in range(n):
        r = find(i)
        zs.setdefault(r, [1e9, -1e9])
        z = me.vertices[i].co.z
        zs[r][0] = min(zs[r][0], z)
        zs[r][1] = max(zs[r][1], z)
    info = [("%d verts z %.2f..%.2f" % (s, zs[r][0], zs[r][1]))
            for r, s in c.most_common()]
    return len(c), sizes, info


def prune_far(obj, segs, maxd, min_n=800):
    """Legacy note (encoding round-trip lost this text)."""
    me = obj.data
    n = len(me.vertices)
    parent = list(range(n))

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    for e in me.edges:
        a, b = find(e.vertices[0]), find(e.vertices[1])
        if a != b:
            parent[a] = b
    groups = {}
    for i in range(n):
        groups.setdefault(find(i), []).append(i)

    dead = []
    kept = 0
    for root, idxs in groups.items():
        c = V(0, 0, 0)
        for i in idxs:
            c += me.vertices[i].co
        c /= float(len(idxs))
        if len(idxs) >= min_n and any(seg_dist(c, a, b) <= maxd for a, b in segs):
            kept += 1
        else:
            dead.extend(idxs)
    if dead:
        bm = bmesh.new()
        bm.from_mesh(me)
        bm.verts.ensure_lookup_table()
        bmesh.ops.delete(bm, geom=[bm.verts[i] for i in dead], context="VERTS")
        bm.to_mesh(me)
        bm.free()
    me.update()
    log("PRUNE %s islands=%d kept=%d removed=%d verts left=%d"
        % (obj.name, len(groups), kept, len(dead), len(me.vertices)))


# ===========================================================================
REGION_SEG = []


def build_regions():
    REGION_SEG[:] = [
        ("head", A["HEAD_C"], A["HEAD_C"] + V(0, 0, 0.02)),
        ("neck", A["NECK"][0], A["NECK"][2]),
        ("torso", V(0.20, 0.15, 0.900), V(0.188, 0.005, 1.420)),
        ("pelvis", V(0.20, 0.160, 0.855), V(0.20, 0.150, 0.980)),
        ("arm_l", A["SHL"], A["WRL"]), ("arm_r", A["SHR"], A["WRR"]),
        ("hand_l", A["WRL"], A["HDL"]), ("hand_r", A["WRR"], A["HDR"]),
        ("thigh_l", A["HIPL"], V(0.318, 0.200, 0.700)),
        ("thigh_r", A["HIPR"], V(0.100, 0.078, 0.700)),
        ("shin_l", V(0.325, 0.200, 0.520), A["ANKL"]),
        ("shin_r", V(0.100, 0.055, 0.520), A["ANKR"]),
        ("foot_l", A["ANKL"], A["FOOTL"][1]), ("foot_r", A["ANKR"], A["FOOTR"][1]),
    ]


def seg_dist(p, a, b):
    ab = b - a
    L = ab.length_squared
    if L < 1e-9:
        return (p - a).length
    t = max(0.0, min(1.0, (p - a).dot(ab) / L))
    return (p - (a + ab * t)).length


def tag_vertices(obj, allowed):
    out = []
    for v in obj.data.vertices:
        p = v.co
        best, bn = 1e9, "?"
        for name, a, b in allowed:
            d = seg_dist(p, a, b)
            if d < best:
                best, bn = d, name
        out.append(bn)
    return out


GARMENT_REGION = {
    "clothes": ("torso", "neck"),
    "skirt": ("pelvis", "thigh_l", "thigh_r"),
    "socks": ("shin_l", "shin_r"),
    "boots": ("foot_l", "foot_r"),
    "glove": ("hand_l", "hand_r"),
}
# 每件衣服的有效高度窗（m），窗外的皮肤本来就不该被这件衣服盖住
ZWIN = {"socks": (0.00, 0.34), "boots": (0.00, 0.28), "glove": (0.90, 1.80)}


def poke_report(objs, subjects, tol_out=0.060, tol_in=0.012, label=""):
    """Legacy note: original Chinese text lost in an encoding round-trip."""
    from mathutils.bvhtree import BVHTree
    rows = []
    dg = bpy.context.evaluated_depsgraph_get()
    for g, regions in GARMENT_REGION.items():
        if g not in objs:
            continue
        bvh = BVHTree.FromObject(objs[g], dg)
        n_reg = n_cov = n_out = 0
        worst = 0.0
        zlo, zhi = ZWIN.get(g, (-9.0, 9.0))
        for body, tags in subjects:
            for i, v in enumerate(body.data.vertices):
                if tags[i] not in regions:
                    continue
                if not (zlo <= v.co.z <= zhi):
                    continue
                n_reg += 1
                p = v.co
                n = v.normal
                if n.length < 1e-6:
                    continue
                n = n.normalized()
                hit = bvh.ray_cast(p + n * 0.0015, n, tol_out)
                if hit[0] is not None:
                    n_cov += 1          #  -> ?                    continue
                # 反向 1.5mm 起测：布在皮肤后面 5~6cm 的法向偏差不算穿出
                hit2 = bvh.ray_cast(p - n * 0.0015, -n, tol_in)
                if hit2[0] is not None:
                    n_cov += 1          # ?1cm  ->
                    n_out += 1
                    if hit2[3] > worst:
                        worst = hit2[3]
        pct = 100.0 * n_out / max(1, n_cov)
        rows.append((g, n_reg, n_out, pct, worst * 1000.0, n_cov))
        log("POKE%s %-7s region=%6d covered=%6d out=%5d %6.2f%% worst=%6.1fmm" %
            (label, g, n_reg, n_cov, n_out, pct, worst * 1000.0))
    return rows


def shrink_bad(objs, subjects, rounds=2, tol=0.002):
    from mathutils.bvhtree import BVHTree
    dg = bpy.context.evaluated_depsgraph_get()
    for rnd in range(rounds):
        moved = 0
        for g, regions in GARMENT_REGION.items():
            if g not in objs:
                continue
            bvh = BVHTree.FromObject(objs[g], dg)
            for body, tags in subjects:
                for v in body.data.vertices:
                    if tags[v.index] not in regions:
                        continue
                    loc, nor, idx, dist = bvh.find_nearest(v.co)
                    if loc is None:
                        continue
                    proj = (v.co - loc).dot(nor)
                    if proj > tol:
                        need = min(proj - tol + 0.004, 0.030)
                        v.co = v.co - nor * need
                        moved += 1
            for body, tags in subjects:
                body.data.update()
        log("SHRINK round", rnd + 1, "moved", moved)
        if not moved:
            break


# ===========================================================================
VIEWS = {"front": (1.0, 0.0, 0.06), "q34": (0.80, -0.62, 0.10), "left": (0.0, 1.0, 0.06)}


def aim_cam(sc, cam, view, pts, pad=1.08):
    xs = [p.x for p in pts]
    ys = [p.y for p in pts]
    zs = [p.z for p in pts]
    lo = Vector((min(xs), min(ys), min(zs)))
    hi = Vector((max(xs), max(ys), max(zs)))
    ctr = (lo + hi) / 2.0
    cam.location = ctr + Vector(VIEWS[view]).normalized() * 10.0
    cam.rotation_euler = (ctr - cam.location).to_track_quat("-Z", "Y").to_euler()
    asp = sc.render.resolution_x / float(sc.render.resolution_y)
    cam.data.ortho_scale = max(hi.x - lo.x, hi.y - lo.y, (hi.z - lo.z) * asp) * pad
    return ctr, hi - lo


def bounds_of(visible):
    pts = []
    for o in bpy.context.scene.objects:
        if o.type != "MESH" or o.name not in visible:
            continue
        for c in o.bound_box:
            pts.append(o.matrix_world @ Vector(c))
    return pts


def setup_world(engine):
    sc = bpy.context.scene
    if sc.world is None:
        sc.world = bpy.data.worlds.new("W")
    sc.world.use_nodes = True
    bg = sc.world.node_tree.nodes["Background"]
    if engine == "EEVEE":
        bg.inputs[0].default_value = (0.62, 0.62, 0.63, 1)
        bg.inputs[1].default_value = 0.85
    else:
        bg.inputs[0].default_value = (0.10, 0.10, 0.11, 1)
        bg.inputs[1].default_value = 1.0


def add_lights():
    for name, loc, energy, size in (
            ("key", (1.6, -1.2, 1.9), 900.0, 2.2),
            ("fill", (-0.4, 1.9, 1.2), 300.0, 2.6),
            ("rim", (-1.8, -0.6, 2.2), 500.0, 1.6)):
        ld = bpy.data.lights.new(name, "AREA")
        ld.energy = energy
        ld.size = size
        lo = bpy.data.objects.new(name, ld)
        bpy.context.scene.collection.objects.link(lo)
        lo.location = loc
        d = Vector((0.1, 0.05, 1.1)) - Vector(loc)
        lo.rotation_euler = d.to_track_quat("-Z", "Y").to_euler()


def render_set(tag, views, visible, w=1400, h=1600, engine="WB"):
    sc = bpy.context.scene
    if engine == "WB":
        sc.render.engine = "BLENDER_WORKBENCH"
        sh = sc.display.shading
        sh.light = "STUDIO"
        sh.color_type = "TEXTURE"
        sh.show_object_outline = False
        sh.show_shadows = True
        sh.show_cavity = True
        sh.cavity_type = "BOTH"
    else:
        sc.render.engine = "BLENDER_EEVEE_NEXT"
        sc.eevee.taa_render_samples = 24
        if hasattr(sc.eevee, "use_raytracing"):
            sc.eevee.use_raytracing = False
        sc.view_settings.view_transform = "AgX"
        try:
            sc.view_settings.look = "AgX - Medium High Contrast"
        except Exception:
            pass
        sc.view_settings.exposure = -0.35
    setup_world(engine)
    sc.render.resolution_x = w
    sc.render.resolution_y = h
    sc.render.film_transparent = False
    if bpy.data.objects.get("Cam") is None:
        cd = bpy.data.cameras.new("Cam")
        cd.type = "ORTHO"
        cam = bpy.data.objects.new("Cam", cd)
        sc.collection.objects.link(cam)
        sc.camera = cam
    cam = bpy.data.objects["Cam"]
    for o in sc.objects:
        if o.type == "MESH":
            o.hide_render = o.name not in visible
    pts = bounds_of(visible)
    for vn in views:
        aim_cam(sc, cam, vn, pts)
        sc.render.filepath = os.path.join(PARTS, "bodyv2_%s%s.png" % (tag, vn))
        try:
            bpy.ops.render.render(write_still=True)
            log("RENDER", sc.render.filepath)
        except Exception as e:
            log("RENDER FAIL", engine, vn, e)
            return False
    return True


# =========================================================================== ?
def stage_body():
    voxel = arg("voxel", 0.005)
    smooth_it = arg("smooth", 8)
    smooth_f = arg("smoothf", 0.5)
    decim = arg("decim", 0.45)
    bore = arg("bore", 1.0)
    slim_x = arg("slimx", 0.86)
    do_eevee = arg("eevee", 0)   #  Tripo ?EEVEE ?BaseColor ?Mix(,?=
                                 #  Workbench TEXTURE

    objs = load_parts()
    measure()
    build_regions()
    mat = skin_material()

    bm = build_raw(bore, slim_x)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    me = bpy.data.meshes.new("body_raw")
    bm.to_mesh(me)
    bm.free()
    body = bpy.data.objects.new("person_body", me)
    bpy.context.scene.collection.objects.link(body)
    me.materials.append(mat)
    log("RAW", len(me.vertices), "v", len(me.polygons), "f")

    solidify(body, voxel, smooth_it, smooth_f, decim)
    nc, sizes, info = connected_components(body)
    # 期望 3 个连通壳：躯干+双臂+头（z 0.69~1.67）一个，两条「小腿+踝+脚」各一个
    # ——人体不造大腿以下到脚踝之间的实心段（那一段由源 `legs`/袜子填），所以
    # 两条腿的脚部壳只会和源网格相接，不会和本体熔在一起。少于 3 说明有块体没接上。
    log("CONNECTED components =", nc, "(expect 3: torso+arms+head, foot_l, foot_r)")
    for s in info:
        log("  comp:", s)
    if nc < 3:
        log("WARNING: a limb failed to fuse -> raise --bore")

    # ---- ?y 0.12~0.17?y 0.06?    #
    if "legs" in objs:
        prune_far(objs["legs"], [(A["HIPL"], V(0.318, 0.200, 0.740)),
                                 (V(0.325, 0.200, 0.520), A["ANKL"]),
                                 (A["HIPR"], V(0.120, 0.135, 0.560)),
                                 (V(0.120, 0.135, 0.560), A["ANKR"])], 0.110, 800)
    if "arm_skin" in objs:
        # ?arm_skin ?4 ?/ 6cm?        #
        prune_far(objs["arm_skin"], [(A["SHL"], A["WRL"]), (A["SHR"], A["WRR"])], 0.060, 300)

    # ---- 人体本体 + 逐顶点区域标签
    subj_body = (body, tag_vertices(body, REGION_SEG))
    subjects = [subj_body]
    for g in ("legs", "arm_skin"):
        if g in objs:
            subjects.append((objs[g], tag_vertices(objs[g], REGION_SEG)))
    report = poke_report(objs, subjects)
    pokes = {r[0]: (r[1], r[2], r[3], r[4], r[5]) for r in report}

    # ---- join ?+
    keep = [g for g in ("face", "hair", "legs", "arm_skin") if g in objs]
    bpy.ops.object.select_all(action="DESELECT")
    for g in keep:
        objs[g].select_set(True)
    body.select_set(True)
    bpy.context.view_layer.objects.active = body
    bpy.ops.object.join()
    body = bpy.context.view_layer.objects.active
    body.name = "person_body"
    log("MERGED", len(body.data.vertices), "v", len(body.data.polygons), "f",
        "mats", len(body.data.materials))

    # ----
    ok = {"person_body"}
    dressed = ok | set(objs.keys())
    render_set("naked_", ["front", "q34", "left"], ok, engine="WB")
    render_set("dressed_", ["front", "q34"], dressed, engine="WB")
    if do_eevee:
        render_set("eevee_naked_", ["front", "q34", "left"], ok, engine="EEVEE")
        render_set("eevee_dressed_", ["front", "q34"], dressed, engine="EEVEE")
    # ----
    bpy.ops.object.select_all(action="DESELECT")
    body.select_set(True)
    bpy.context.view_layer.objects.active = body
    p = os.path.join(PARTS, "char_body_full.glb")
    bpy.ops.export_scene.gltf(filepath=p, export_format="GLB", use_selection=True,
                              export_apply=True, export_yup=True)
    log("EXPORT", p, os.path.getsize(p))
    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(PARTS, "person_body.blend"))

    co = [body.matrix_world @ Vector(c) for c in body.bound_box]
    tri = sum(len(pp.vertices) - 2 for pp in body.data.polygons)
    log("BBOX x %.3f..%.3f y %.3f..%.3f z %.3f..%.3f" %
        (min(p.x for p in co), max(p.x for p in co),
         min(p.y for p in co), max(p.y for p in co),
         min(p.z for p in co), max(p.z for p in co)))
    log("STATS tris=%d verts=%d comps=%d" % (tri, len(body.data.vertices), nc))
    log("POKE_FINAL", json.dumps({k: {"n": v[0], "out": v[1], "pct": round(v[2], 3),
                                      "worst_mm": round(v[3], 1)} for k, v in pokes.items()}))


STAGE = arg("stage", "body")
if STAGE == "body":
    stage_body()
log("DONE", STAGE)

