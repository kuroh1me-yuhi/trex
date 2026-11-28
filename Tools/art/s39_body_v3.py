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
from mathutils.bvhtree import BVHTree
from mathutils.kdtree import KDTree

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
        HEAD_C=V(0.184, -0.036, 1.553), HEAD_R=(0.052, 0.084, 0.106),
        JAW_C=V(0.215, -0.036, 1.458), JAW_R=(0.030, 0.046, 0.029),
        NECK=(V(0.187, 0.012, 1.372), V(0.186, -0.018, 1.446), V(0.174, -0.030, 1.492)),
        NECK_R=(0.061, 0.053, 0.044),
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
        # 头球必须完全缩进源 face 网格内部：face 只是脸壳，头骨越出前表面就会
        # 在脸上糊出一层白（"双份头"）。因此半径按 face bbox 的 88~92% 取，
        # 且中心后移，保证 头前缘 < hi.x。
        A["HEAD_C"] = V(hi.x - 0.105, cy, (lo.z + hi.z) * 0.5)
        A["HEAD_R"] = (0.052,
                       max(0.070, (hi.y - lo.y) * 0.5 * 0.90),
                       max(0.090, (hi.z - lo.z) * 0.5 * 0.92))
        # 下颌/下巴：必须放在**脸的前下方**（x 接近脸面），早年放在 hi.x-0.128
        # 等于放到了后脑勺，所以正面看没有下巴、脸下缘像被切了一刀
        A["JAW_C"] = V(hi.x - 0.072, cy, lo.z + 0.021)
        A["JAW_R"] = (0.030, max(0.044, (hi.y - lo.y) * 0.27), 0.029)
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
        FOOTR=(V(-0.178, 0.020, 0.052), V(-0.052, 0.020, 0.038)),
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


def skin_material(rgb=None):
    """肤色材质。rgb 传 None 用默认；传则用从源 `legs` 贴图采到的平均色，
    避免大腿中段出现"新肤色 / 源贴图"的色带。"""
    col = rgb if rgb else SKIN_RGB
    m = bpy.data.materials.new("BodySkin")
    m.use_nodes = True
    b = m.node_tree.nodes.get("Principled BSDF")
    b.inputs["Base Color"].default_value = (*col, 1.0)
    b.inputs["Roughness"].default_value = SKIN_ROUGH
    for key in ("Specular IOR Level", "Specular"):
        if key in b.inputs:
            b.inputs[key].default_value = 0.35
            break
    m.diffuse_color = (*col, 1.0)
    m.roughness = SKIN_ROUGH
    return m


# ===========================================================================
def add_foot(bm, ank, heel, toe, out_sign, bore=1.0):
    """一只脚：踝柱 + 平底、跟部厚、前掌宽、脚尖收的鞋型脚（超椭圆截面）。

    截面用显式 u/v 轴（u=+Y 横向、v=+Z 竖直），并且是 exp=3 的超椭圆
    （圆角矩形），这样底面是**平**的、两侧是**平**的 —— 用普通椭圆截面
    + remesh + smooth 会被搓成一颗球（上一版就是这样）。每站给
    (t, z_lo, z_hi, 横向半宽)，t=0 脚跟、t=1 脚尖。
    """
    u, v = V(0, 1, 0), V(0, 0, 1)
    fd = toe - heel
    L = fd.length
    if L < 1e-5:
        return
    fd = fd / L
    EXP = 3.0
    # 脚趾外偏 8 度
    to = math.tan(math.radians(8.0))
    # 竖直范围以"脚跟/脚尖两点里较低的 z"为基准，保证整只脚在靴子里
    zref = min(heel.z, toe.z) - 0.013
    PROF = [  # (t, z_lo, z_hi, w)
        (0.00, zref + 0.012, zref + 0.056, 0.023),
        (0.12, zref + 0.002, zref + 0.060, 0.030),
        (0.30, zref + 0.006, zref + 0.052, 0.032),
        (0.50, zref + 0.012, zref + 0.045, 0.034),   # 足弓内凹：底面抬起
        (0.70, zref + 0.008, zref + 0.038, 0.035),
        (0.86, zref + 0.001, zref + 0.032, 0.031),
        (0.95, zref + 0.002, zref + 0.026, 0.024),
        (1.00, zref + 0.008, zref + 0.020, 0.014),
    ]
    rings = []
    N = 14
    for t, zlo, zhi, w in PROF:
        c = heel + fd * (L * t)
        c.y += out_sign * to * (L * (t - 0.5))
        cz = (zlo + zhi) * 0.5
        rz = (zhi - zlo) * 0.5
        ry = w
        ring = []
        for i in range(N):
            a = 2.0 * math.pi * i / N
            ca, sa = math.cos(a), math.sin(a)
            # 超椭圆：|x|^n + |y|^n = 1 的参数化（圆角矩形）
            s = 2.0 / EXP
            py = ry * math.copysign(abs(ca) ** s, ca)
            pz = rz * math.copysign(abs(sa) ** s, sa)
            ring.append(bm.verts.new(V(c.x, c.y + py * bore, cz + pz * bore)))
        rings.append(ring)
    for i in range(len(rings) - 1):
        bridge(bm, rings[i], rings[i + 1])
    bm.faces.new(list(reversed(rings[0])))
    bm.faces.new(rings[-1])
    # 踝柱：从踝点下到脚背（把踝和脚连起来）
    hp = heel + fd * (L * 0.12)
    tube(bm, [ank, V(hp.x, hp.y, hp.z + 0.048)],
         [0.026 * bore, 0.021 * bore], 12)
    # 后跟球：让脚跟是圆的，不是切平的一刀
    hb = heel + fd * (L * 0.05)
    ellipsoid(bm, V(hb.x, hb.y, hb.z + 0.002),
              (0.024 * bore, 0.023 * bore, 0.028 * bore), 12, 10)
    # 五趾：大趾最粗最长、末端圆钝，趾间留缝（并在同一段里，不要求分件）
    for k in range(5):
        ty = (k - 2.0) * 0.0125 * bore
        base = heel + fd * (L * 0.84)
        base = V(base.x, base.y + ty, base.z)
        ln = (0.032 - 0.0035 * k) * bore
        r0 = (0.0105 - 0.0009 * k) * bore
        tube(bm, [base, base + fd * (ln * 0.55), base + fd * ln],
             [r0, r0 * 0.95, r0 * 0.70], 8)


def add_hand2(bm, wrist, d, u, v, bore=1.0, thumb_sign=1.0):
    """mitten 式手：掌扁椭球 + 拇指短管 + 四指并成一块微弯扁块。

    d = 腕→手方向（沿前臂延长），u = 掌宽方向，v = 掌厚方向。
    """
    # 掌：半长 0.042 / 半宽 0.034 / 半厚 0.014
    cp = wrist + d * (0.040 * bore)
    add_hand(bm, cp, d, u, v, 0.040 * bore, 0.038 * bore, 0.016 * bore)
    # 掌指关节：掌远端一排小隆起
    for k in range(4):
        ky = (k - 1.5) * 0.0195
        ellipsoid(bm, wrist + d * (0.078 * bore) + u * (ky * bore) + v * (0.004 * bore),
                  (0.011 * bore, 0.0085 * bore, 0.010 * bore), 10, 8)
    # 拇指：从掌侧 45 度伸出，半径 0.011、长 0.045
    tb = wrist + d * (0.030 * bore) + u * (thumb_sign * 0.024 * bore)
    td = (d * 0.62 + u * (thumb_sign * 0.74) + v * 0.10).normalized()
    tube(bm, [tb, tb + td * (0.025 * bore), tb + td * (0.045 * bore)],
         [0.013 * bore, 0.011 * bore, 0.008 * bore], 10)
    # 四指分开：每指两段，指间留 ~4 mm 缝，末端向掌侧微弯
    for k in range(4):
        ky = (k - 1.5) * 0.0215                 # 指根横向位置（指间留 ~2.5 mm 缝）
        r0 = 0.0096 - 0.0008 * abs(k - 1.5)     # 中指最粗、小指最细
        p0 = wrist + d * (0.088 * bore) + u * (ky * bore)
        p1 = p0 + d * (0.022 * bore) + v * (0.003 * bore)
        p2 = p1 + d * (0.018 * bore) + v * (0.007 * bore)
        p3 = p2 + d * (0.009 * bore) + v * (0.010 * bore)
        tube(bm, [p0, p1, p2, p3],
             [r0 * bore, r0 * bore, r0 * 0.90 * bore, r0 * 0.72 * bore], 8)


def avg_tex_color(obj):
    """取某对象第一张贴图的平均色（sRGB 像素先转线性），用于把新造肤色对上源皮肤。"""
    tot = [0.0, 0.0, 0.0]
    n = 0
    for m in obj.data.materials:
        if not m or not m.use_nodes:
            continue
        for nd in m.node_tree.nodes:
            if nd.type != "TEX_IMAGE" or nd.image is None:
                continue
            img = nd.image
            try:
                w, h = img.size
                px = list(img.pixels)
            except Exception:
                continue
            step = max(1, (w * h) // 40000) * 4
            for i in range(0, len(px) - 3, step):
                r, g, b, a = px[i], px[i + 1], px[i + 2], px[i + 3]
                if a < 0.5:
                    continue
                tot[0] += r
                tot[1] += g
                tot[2] += b
                n += 1
            break
        if n:
            break
    if not n:
        return None
    return (tot[0] / n, tot[1] / n, tot[2] / n)


def build_raw(bore, slim_x=0.90):
    HEAD_C, HEAD_R = A["HEAD_C"], A["HEAD_R"]
    bm = bmesh.new()

    # ---- ?3 ?loft?/  /  / ?
    TORSO = [
        (0.700, 0.200, 0.178, 0.014, 0.020),
        (0.740, 0.200, 0.176, 0.028, 0.038),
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

    # ---- 胸部：一片宽的胸廓隆起来打底 + 两个更扁的小丘，remesh 后是胸不是两颗球
    # ---- 胸部：一片宽的胸廓打底 + 每侧一个"水滴"（下缘圆、上缘收进胸廓）
    # 竖向半轴 0.054（比上一版 0.042 高 29%），中心下移让下缘更圆
    # 注意：躯干在 z 1.20~1.26 的前表面在 x≈0.251（cx 0.172 + rx 0.079），
    # 胸的椭球必须让前缘明显越过它，否则整颗埋在躯干里、渲染上看不见（第三轮就是这个坑）
    ellipsoid(bm, V(0.198, 0.050, 1.236), (0.042, 0.100, 0.052), 18, 12)
    for sy in (1, -1):
        # 主体：略微收进躯干，露出的部分成楔形而不是整颗球
        ellipsoid(bm, V(0.234, 0.050 + sy * 0.048, 1.222),
                  (0.044, 0.052, 0.060), 16, 12)
        # 上缘收束：小一号、更靠里，remesh 后把水滴的尖顶拉出来
        ellipsoid(bm, V(0.222, 0.050 + sy * 0.049, 1.268),
                  (0.032, 0.044, 0.032), 14, 10)
    # ---- 臀部：向后（-X）鼓、不向两侧鼓，且与大腿球面过渡，消除胯下硬折面
    for sy in (1, -1):
        ellipsoid(bm, V(0.126, 0.152 + sy * 0.052, 0.885),
                  (0.062, 0.062, 0.075), 16, 12)
    for S in (A["SHL"], A["SHR"]):
        ellipsoid(bm, V(S.x, S.y - math.copysign(0.030, S.y - 0.03), S.z),
                  (0.058, 0.062, 0.066), 14, 10)
    # ---- 斜方肌/锁骨过渡：只在**横向**加宽肩颈之间的坡度，x 必须留在躯干前表面之内
    # （放太前会在胸前鼓出两道横棱，看着像胸肌）
    for sy in (1, -1):
        ellipsoid(bm, V(0.150, 0.040 + sy * 0.072, 1.350),
                  (0.055, 0.086, 0.022), 16, 10)
        ellipsoid(bm, V(0.170, 0.040 + sy * 0.044, 1.316),
                  (0.040, 0.052, 0.018), 14, 10)
    #  remesh
    for p, r in ((A["ELL"], 0.040), (A["ELR"], 0.040),
                 (A["WRL"], 0.030), (A["WRR"], 0.030),
                 (A["HIPL"], 0.086), (A["HIPR"], 0.086),
                 (A["ANKL"], 0.042), (A["ANKR"], 0.042),
                 (A["NECK"][0], 0.060)):
        ellipsoid(bm, p, (r, r, r), 12, 8)

    # ---- 双臂（24 站，肘部插值更密 -> 消除环状棱）
    ARM_R = [0.052, 0.047, 0.042, 0.036, 0.034, 0.038, 0.032, 0.026]
    NA = 24
    for S, E, W, H in ((A["SHL"], A["ELL"], A["WRL"], A["HDL"]),
                       (A["SHR"], A["ELR"], A["WRR"], A["HDR"])):
        d = (H - W)
        d = d.normalized() if d.length > 1e-6 else Vector((0, 0, 1))
        path = catmull([S, E, W, W + d * 0.020], NA)
        rr = []
        for i in range(NA):
            k = i / (NA - 1.0) * (len(ARM_R) - 1)
            i0 = min(int(k), len(ARM_R) - 2)
            fr = k - i0
            rr.append((ARM_R[i0] * (1 - fr) + ARM_R[i0 + 1] * fr) * bore)
        tube(bm, path, rr, 12)
        u = Vector((0, 0, 1)).cross(d)
        if u.length < 1e-4:
            u = Vector((0, 1, 0))
        u.normalize()
        v = d.cross(u).normalized()
        add_hand2(bm, W, d, u, v, bore, thumb_sign=(1.0 if S.y > 0 else -1.0))

    # ----  + ?+
    NECK, NECK_R = A["NECK"], A["NECK_R"]
    tube(bm, catmull(list(NECK), 5),
         [NECK_R[0], NECK_R[0], NECK_R[1], NECK_R[2], NECK_R[2]], 12)
    ellipsoid(bm, HEAD_C, HEAD_R, 18, 12)
    ellipsoid(bm, A["JAW_C"], A["JAW_R"], 16, 10)

    # ---- 大腿：到 z 0.600 收细（与小腿上端重叠 0.14 m，voxel remesh 后焊成 1 壳）
    for hip, mid_pt in ((A["HIPL"], V(0.318, 0.200, 0.755)),
                        (A["HIPR"], V(0.120, 0.135, 0.755))):
        end = V(mid_pt.x, mid_pt.y, 0.640)
        pts = catmull([hip, mid_pt, end], 12)
        # 收得比源补丁更细，让大腿表面由源贴图皮肤承担，避免"新皮套裙"式外挂边
        rr = [0.080, 0.077, 0.073, 0.068, 0.062, 0.057,
              0.052, 0.047, 0.043, 0.039, 0.035, 0.031]
        tube(bm, pts, [r * bore for r in rr], 14)

    # ---- 小腿：从 z 0.745 起（穿进大腿），13 站；带腓肠肌鼓形
    for kne, calf, ank, top, prof in (
            (V(0.325, 0.200, 0.640), V(0.332, 0.200, 0.380), A["ANKL"],
             V(0.322, 0.200, 0.745),
             [0.038, 0.041, 0.043, 0.043, 0.042, 0.041, 0.042,
              0.045, 0.049, 0.047, 0.041, 0.033, 0.027]),
            (V(0.115, 0.100, 0.660), V(0.010, 0.060, 0.390), A["ANKR"],
             V(0.118, 0.108, 0.760),
             [0.039, 0.042, 0.045, 0.045, 0.044, 0.043, 0.044,
              0.047, 0.050, 0.047, 0.042, 0.034, 0.028])):
        pts = catmull([top, kne, calf, ank], 13)
        # 0.965：小腿被贴身红袜包裹，新造小腿比源袜内表面再让 1.5 mm，
        # 否则 socks 口径的穿出率会顶到 52% 以上（源袜是薄片，没有让位空间）
        tube(bm, pts, [r * bore * 0.965 for r in prof], 14)

    # ---- 双脚：踝柱 + 脚跟球 + 足弓 + 前掌 + 脚尖（按左右靴各自朝向，收进靴内）
    for ank, (heel, toe), sgn in ((A["ANKL"], A["FOOTL"], 1.0),
                                  (A["ANKR"], A["FOOTR"], -1.0)):
        fd = toe - heel
        h2 = heel + fd * 0.05
        t2 = toe - fd * 0.05
        add_foot(bm, ank, h2, t2, sgn, bore)
    return bm


def push_patch_inward(po, segs, dist=0.010, reach=0.16):
    """把源皮肤补丁沿「到腿轴的径向」整体推进 dist，让它稳定沉到新皮肤里面。

    源补丁是一张零厚度的撕裂薄片。沿**顶点法线**推进（s39_unify_skin3 的做法）
    对撕边上的毛刺并不可靠 —— 毛刺的法线是歪的，推完仍会露在外面，渲染出来
    就是腿侧那圈"荷叶边"。沿径向推进对整张片近似刚性，毛刺会跟着一起沉下去。
    """
    me = po.data
    mw = po.matrix_world
    mi = mw.inverted()
    moved = 0
    for v in me.vertices:
        p = mw @ v.co
        best_q = None
        bd = 1e9
        for a, b in segs:
            ab = b - a
            L2 = ab.length_squared
            t = 0.0 if L2 < 1e-12 else max(0.0, min(1.0, (p - a).dot(ab) / L2))
            q = a + ab * t
            d = (p - q).length
            if d < bd:
                bd = d
                best_q = q
        if best_q is None or bd < 1e-5 or bd > reach:
            continue
        v.co = mi @ (p + (best_q - p) / bd * dist)
        moved += 1
    me.update()
    log("PATCH_PUSH %d/%d verts inward %.1fmm" % (moved, len(me.vertices), dist * 1000.0))
    return moved


def smooth_band(obj, zlo, zhi, passes=3, f=0.5):
    """对 z 落在 [zlo,zhi] 的顶点（含一环邻居）做几何拉普拉斯。

    踝柱、脚背、脚跟球三者在踝关节处汇合，voxel remesh 会在这个环带熔出一圈
    皱褶（qa 里像"手镯"）。整身平滑会把胸腰也软化，所以只熨这条带。
    """
    me = obj.data
    vs = me.vertices
    nv = len(vs)
    adj = [[] for _ in range(nv)]
    for e in me.edges:
        a, b = e.vertices
        adj[a].append(b)
        adj[b].append(a)
    sel = set(i for i in range(nv) if zlo <= vs[i].co.z <= zhi)
    shell = set(sel)
    for i in sel:
        for j in adj[i]:
            shell.add(j)
    for _ in range(passes):
        tmp = []
        for i in shell:
            nb = adj[i]
            if not nb:
                continue
            acc = Vector((0.0, 0.0, 0.0))
            for j in nb:
                acc += vs[j].co
            tmp.append((i, vs[i].co.lerp(acc / len(nb), f)))
        for i, p in tmp:
            vs[i].co = p
    me.update()
    log("BANDSMOOTH z=%.2f..%.2f verts=%d passes=%d" % (zlo, zhi, len(sel), passes))


def grow_under_patches(body, patches, margin=0.0035, iters=2, band=0.055,
                       sample=12000, k=10, smooth_geo=3, zmin=0.30):
    """把人体表面在"源皮肤补丁"覆盖到的地方向外顶出一点。

    不删任何几何（上一轮试过删补丁岛，把可见的大腿皮肤一起删掉、腿变成白薄带，
    已回退）。做法是反的：让**新皮肤始终略大于源补丁**，补丁被完全包住。
      * 对每个补丁顶点 p，用人体 BVH 求最近点 (loc,nor,dist)，符号 d=(p-loc)·nor；
      * d > -margin 说明补丁贴在皮肤外侧（或只差 3 mm 以内）→ 该处人体要顶出
        d+margin；
      * 把需要的顶出量写进最近的若干人体顶点，取 max；
      * 沿网格边对顶出量做 Laplacian 平滑（去掉台阶），再沿顶点法线位移。
    返回 (被移动的顶点数, 最大顶出量 mm)。
    """
    me = body.data
    dg = bpy.context.evaluated_depsgraph_get()
    bvh = BVHTree.FromObject(body, dg)
    vs = me.vertices
    nv = len(vs)
    kd = KDTree(nv)
    for i in range(nv):
        kd.insert(vs[i].co, i)
    kd.balance()
    # ---- 第一步：对每个补丁顶点求它相对人体表面的外法向外移量 d
    samp = []
    for po in patches:
        if po is None or po.type != "MESH":
            continue
        pv = po.data.vertices
        st = max(1, len(pv) // sample)
        for i in range(0, len(pv), st):
            p = po.matrix_world @ pv[i].co
            loc, nor, idx, dist = bvh.find_nearest(p)
            if loc is None or dist > 0.045:
                continue
            samp.append((p.copy(), (p - loc).dot(nor)))
    if not samp:
        log("GROW no patch near the skin (samp=0)")
        return 0, 0.0
    kk = min(len(samp), k)
    kps = KDTree(len(samp))
    for i, (p, d) in enumerate(samp):
        kps.insert(p, i)
    kps.balance()

    # ---- 第二步：每个体顶点取邻域**中位数**，不让补丁撕边的毛刺带着皮肤走
    # （上一版把每个补丁顶点的 d 直接写进最近 4 个体顶点 → 补丁的锯齿原样
    #   印到皮肤上，成为腿侧那圈"荷叶边"，第六轮定位到的硬缺陷就在这里）
    push = [0.0] * nv
    hit = 0
    for i in range(nv):
        if vs[i].co.z < zmin:
            continue
        best = kps.find_n(vs[i].co, kk)
        if not best:
            continue
        ds = sorted(samp[j][1] for (_c, j, _dd) in best)
        d_med = ds[len(ds) // 2]
        near = best[0][2]
        if d_med <= -margin or near > band:
            continue
        need = min(0.008, d_med + margin)
        if need <= 0.0005:
            continue
        hit += 1
        push[i] = need * (1.0 - near / (2.0 * band))
    adj = [[] for _ in range(nv)]
    for e in me.edges:
        a, b = e.vertices
        adj[a].append(b)
        adj[b].append(a)
    for _ in range(iters):
        new = push[:]
        for i in range(nv):
            nb = adj[i]
            if not nb:
                continue
            s = 0.0
            for j in nb:
                s += push[j]
            new[i] = 0.5 * push[i] + 0.5 * (s / len(nb))
        push = new
    moved = 0
    mx = 0.0
    for i in range(nv):
        if push[i] > 1e-5:
            vs[i].co = vs[i].co + vs[i].normal * push[i]
            moved += 1
            if push[i] > mx:
                mx = push[i]
    me.update()

    # ---- 几何拉普拉斯：只作用在"被顶出的一圈 + 它们的一环邻居"上。
    # 场平滑（上面 iters 轮）压不掉几何上的高频锯齿，必须平滑网格本身；
    # 混进未位移的邻居一起平均，正好把凸起的薄刺拉回平滑轮廓。
    if smooth_geo > 0 and moved:
        sel = set(i for i in range(nv) if push[i] > 1e-5)
        shell = set(sel)
        for i in sel:
            for j in adj[i]:
                shell.add(j)
        for _ in range(smooth_geo):
            newp = []
            for i in shell:
                nb = adj[i]
                if not nb:
                    continue
                acc = Vector((0.0, 0.0, 0.0))
                for j in nb:
                    acc += vs[j].co
                newp.append((i, vs[i].co.lerp(acc / len(nb), 0.5)))
            for i, p in newp:
                vs[i].co = p
        me.update()
    log("GROW hit=%d moved=%d max=%.1fmm geo=%d" % (hit, moved, mx * 1000.0, smooth_geo))

    # ---- 复核：顶出之后源补丁还有多少顶点露在皮肤外面
    # 只统计"贴在皮肤附近"的补丁点（<=30mm），离得很远的点属于源组里被误分的碎岛
    # （例如 legs 里 y 0.26~0.35 的髋侧片），它们本来就不在皮肤表面上，不该计入接缝。
    bvh2 = BVHTree.FromObject(body, bpy.context.evaluated_depsgraph_get())
    nout = 0
    nnear = 0
    ntot = 0
    worst = -1.0
    for po in patches:
        if po is None or po.type != "MESH":
            continue
        pv = po.data.vertices
        st = max(1, len(pv) // sample)
        for i in range(0, len(pv), st):
            p = po.matrix_world @ pv[i].co
            loc, nor, idx, dist = bvh2.find_nearest(p)
            if loc is None:
                continue
            ntot += 1
            if dist > 0.030:
                continue
            nnear += 1
            d = (p - loc).dot(nor)
            if d > 0.0:
                nout += 1
                if d > worst:
                    worst = d
    log("SEAM patch_near_out=%d/%d (of %d sampled) worst=%.2fmm"
        % (nout, nnear, ntot, worst * 1000.0))
    return moved, mx


def solidify(obj, voxel, smooth_it, smooth_f, decim, subdiv=1):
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
    # 焊完再细分一次：remesh 出来的等值面有小台阶，Catmull-Clark 一次就圆滑
    if subdiv > 0:
        md = obj.modifiers.new("sub", "SUBSURF")
        md.levels = subdiv
        md.render_levels = subdiv
        md.use_limit_surface = True
        bpy.ops.object.modifier_apply(modifier=md.name)
    bpy.ops.object.shade_smooth()
    me.update()
    tris = sum(len(p.vertices) - 2 for p in me.polygons)
    log("POST", len(me.vertices), "v", len(me.polygons), "f", tris, "tris")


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
    """三点光（与 s39_body_polish.py 的验收光照一致：55/20/40 W，跟踪 (0,0,1)）。"""
    sc = bpy.context.scene
    for name, loc, energy, size, col in (
            ("key", (2.6, -2.2, 3.0), 55.0, 4.0, (1.0, 0.97, 0.92)),
            ("fill", (-2.8, -1.8, 1.3), 20.0, 5.0, (0.86, 0.90, 1.0)),
            ("rim", (-1.0, 2.8, 2.3), 40.0, 4.0, (0.95, 0.96, 1.0))):
        if bpy.data.objects.get(name):
            continue
        ld = bpy.data.lights.new(name, "AREA")
        ld.energy = energy
        ld.size = size
        ld.color = col
        lo = bpy.data.objects.new(name, ld)
        sc.collection.objects.link(lo)
        lo.location = Vector((0, 0, 1.0)) + Vector(loc)
        c = lo.constraints.new("TRACK_TO")
        c.track_axis = "TRACK_NEGATIVE_Z"
        c.up_axis = "UP_Y"
        tgt = bpy.data.objects.get("tgt_" + name)
        if tgt is None:
            tgt = bpy.data.objects.new("tgt_" + name, None)
            tgt.location = (0.0, 0.0, 1.0)
            sc.collection.objects.link(tgt)
        c.target = tgt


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
        sc.view_settings.exposure = -0.90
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
        sc.render.filepath = os.path.join(PARTS, "bodyv5_%s%s.png" % (tag, vn))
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
    decim = arg("decim", 0.32)
    bore = arg("bore", 1.0)
    slim_x = arg("slimx", 0.80)
    do_eevee = 1                 # EEVEE(AgX) 现在是主渲染器；留开关只为兼容
    subdiv = arg("subdiv", 1)

    objs = load_parts()
    measure()
    build_regions()
    # 肤色：从源 `legs` 贴图采平均色，避免大腿中段出现"新肤色/源贴图"色带
    tint = None
    if "legs" in objs:
        avg = avg_tex_color(objs["legs"])
        log("SKIN_AVG", avg)
        if avg:
            # 贴图里有大量非肤色像素，直接取平均会得到中性灰。强制回暖（R>G>B）
            # 并提亮一档，才和源 legs 的皮肤读起来是同一块皮。
            r0 = min(1.0, avg[0] * 1.36)
            g0 = min(r0 * 0.76, avg[1] * 1.36)
            b0 = min(r0 * 0.68, avg[2] * 1.36)
            tint = (r0, g0, b0)
            log("SKIN_TINT", tuple(round(c, 3) for c in tint))
    # 交付口径：与 s39_unify_skin3.py 的 --tone 默认值一致（0.560,0.410,0.360）
    tone = arg("tone", "0.560,0.410,0.360")
    if tone and tone != "0":
        tint = tuple(float(x) for x in tone.split(","))
        log("SKIN_TONE_CLI", tint)
    mat = skin_material(tint)

    bm = build_raw(bore, slim_x)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    me = bpy.data.meshes.new("body_raw")
    bm.to_mesh(me)
    bm.free()
    body = bpy.data.objects.new("person_body", me)
    bpy.context.scene.collection.objects.link(body)
    me.materials.append(mat)
    log("RAW", len(me.vertices), "v", len(me.polygons), "f")

    solidify(body, voxel, smooth_it, smooth_f, decim, subdiv)
    nc, sizes, info = connected_components(body)
    # 期望 1 个连通壳：大腿到 z 0.600、小腿从 z 0.745 起，重叠 0.145 m，remesh 时焊死
    log("BODY islands =", nc, "(expect 1)")
    for s in info:
        log("  island:", s)
    if nc != 1:
        log("WARNING: 仍有 %d 个壳 -> 加大大腿/小腿重叠或提高 --bore" % nc)

    # 踝关节那一圈（踝柱+脚背+脚跟球汇合处）remesh 熔出的皱褶，只熨这条带；
    # 踝在靴筒里，熨狠一点无害（还能顺带让出袜子的量）
    smooth_band(body, 0.100, 0.250, passes=6, f=0.5)

    # ---- ?y 0.12~0.17?y 0.06?    #
    if "legs" in objs:
        prune_far(objs["legs"], [(A["HIPL"], V(0.318, 0.200, 0.740)),
                                 (V(0.325, 0.200, 0.520), A["ANKL"]),
                                 (A["HIPR"], V(0.120, 0.135, 0.560)),
                                 (V(0.120, 0.135, 0.560), A["ANKR"])], 0.110, 800)
    if "arm_skin" in objs:
        # arm_skin 的 4 片薄壳实际贴在脸颊/腋下/腕上，不在手臂上；只留最靠手臂的一片
        prune_far(objs["arm_skin"], [(A["SHL"], A["WRL"]), (A["SHR"], A["WRR"])], 0.060, 300)

    # ---- 源补丁接缝：把人体在补丁覆盖处顶出 3 mm，让新皮肤始终略大于源补丁
    # （不删几何：删岛会把可见的大腿皮肤一起删掉，上一轮已经踩过）
    if "legs" in objs:
        grow_under_patches(body, [objs["legs"]], margin=0.0030)

    # ---- 人体本体 + 逐顶点区域标签
    subj_body = (body, tag_vertices(body, REGION_SEG))
    subjects = [subj_body]
    for g in ("legs", "arm_skin"):
        if g in objs:
            subjects.append((objs[g], tag_vertices(objs[g], REGION_SEG)))
    report = poke_report(objs, subjects)
    pokes = {r[0]: (r[1], r[2], r[3], r[4], r[5]) for r in report}

    # ---- join 源皮肤件：face/hair/legs 原样保留（人体自带手臂，不再需要 arm_skin）
    # arm_skin 只剩碎薄的片，贴在脸颊/腋下/腕上，读起来像撕裂的贴片，直接丢弃
    if "arm_skin" in objs:
        bpy.data.objects.remove(objs["arm_skin"], do_unlink=True)
        objs.pop("arm_skin", None)
    keep = [g for g in arg("keep", "face,hair").split(",") if g in objs]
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

    # ---- 导出（交付件）
    bpy.ops.object.select_all(action="DESELECT")
    body.select_set(True)
    bpy.context.view_layer.objects.active = body
    p = os.path.join(PARTS, "char_body_full.glb")
    co = [body.matrix_world @ Vector(c) for c in body.bound_box]
    tri = sum(len(pp.vertices) - 2 for pp in body.data.polygons)
    log("BBOX x %.3f..%.3f y %.3f..%.3f z %.3f..%.3f" %
        (min(q.x for q in co), max(q.x for q in co),
         min(q.y for q in co), max(q.y for q in co),
         min(q.z for q in co), max(q.z for q in co)))
    log("STATS tris=%d verts=%d islands=%d" % (tri, len(body.data.vertices), nc))
    bpy.ops.export_scene.gltf(filepath=p, export_format="GLB", use_selection=True,
                              export_apply=True, export_yup=True)
    log("EXPORT", p, os.path.getsize(p))

    # ---- 材质规范化：源 Tripo 材质是 Mix(贴图, 顶点色)，EEVEE 解析不了，直接渲染
    # 会全黑（Workbench 正常）。glTF 导出会把材质烘成 贴图→Principled，所以导出后
    # 把交付件导回来再渲染 —— 渲染的就是交付件本身，图不会骗人。
    bpy.data.objects.remove(body, do_unlink=True)
    bpy.ops.import_scene.gltf(filepath=p)
    body = None
    for o in bpy.context.scene.objects:
        if o.type == "MESH" and not o.name.startswith(("hair", "face", "legs",
                                                       "arm_skin", "clothes", "skirt",
                                                       "socks", "boots", "glove", "case",
                                                       "pouch", "strap", "ribbon",
                                                       "cloth_tatters")):
            if body is None or len(o.data.vertices) > len(body.data.vertices):
                body = o
    body.name = "person_body"
    log("REIMPORT", body.name, len(body.data.vertices), "v",
        len(body.data.materials), "mats")

    # ---- 渲染（EEVEE + AgX + 曝光 -0.90，与验收光照一致）
    # s39_tex.fix_skin_mix：glTF 导入后 BodySkin 的 Mix(MULTIPLY, 顶点色, 肤色)
    # 在本机会被求值成纯白，出图前必须把顶点色那一脚断开
    try:
        sys.path.insert(0, r"E:\gameset\Tools\art")
        # glTF 导入后我方材质名会变成 BodySkin.001：原工程里的同名 datablock 还活着，
        # Blender 于是自动加后缀，而 fix_skin_mix 是按名字精确匹配的 —— 先把名字腾出来
        for m in list(bpy.data.materials):
            if m.name == "BodySkin" or m.name.startswith("BodySkin."):
                if m.users == 0:
                    bpy.data.materials.remove(m)
                else:
                    m.name = "BodySkin_old"
        for m in bpy.data.materials:
            if not m.use_nodes:
                continue
            for nd in m.node_tree.nodes:
                if nd.type == "MIX":
                    a = nd.inputs.get("A")
                    if a is not None and a.is_linked and \
                            a.links[0].from_node.type == "VERTEX_COLOR":
                        m.name = "BodySkin"
                        break
        log("MATNAME", [m.name for m in bpy.data.materials if "Body" in m.name])
        from s39_tex import fix_skin_mix
        fix_skin_mix([o for o in bpy.context.scene.objects if o.type == "MESH"])
    except Exception as e:
        log("SKINFIX FAIL", e)
    ok = {"person_body"}
    dressed = ok | set(o.name for o in bpy.context.scene.objects if o.type == "MESH")
    add_lights()
    render_set("naked_", ["front", "q34", "left"], ok, engine="EEVEE")
    render_set("dressed_", ["front", "q34"], dressed, engine="EEVEE")

    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(PARTS, "person_body.blend"))
    log("SAVE", os.path.join(PARTS, "person_body.blend"))
    log("POKE_FINAL", json.dumps({k: {"n": v[0], "out": v[1], "pct": round(v[2], 3),
                                      "worst_mm": round(v[3], 1)} for k, v in pokes.items()}))


STAGE = arg("stage", "body")
if STAGE == "body":
    stage_body()
log("DONE", STAGE)

