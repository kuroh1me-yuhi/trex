# -*- coding: utf-8 -*-
"""S41b 终末地风格机器：共享建模库（在 blender.exe --background 内运行）。

设计（取代旧版 atlas 单材质方案）
- 几何全部由「环放样 loft」生成：圆角矩形截面（rloft/rbox）、回转体（lathe）、沿折线扫掠的管（tube）、
  球节（ball）。每个基元都是闭合壳，两端封口为 n-gon。不做 box 随意拼接。
- 每台机器恰好 2 个 ResourceLibrary 材质（槽 0 = BODY，槽 1 = RUST），无纯色材质。
  黄色信号 = 顶点色 Col（Color Attribute 节点）与贴图相乘，同一材质内完成。
- 同一台机器的所有基元合并为一个 mesh 对象，应用 smart project UV（全部岛屿在 0–1 内不重叠），
  再三角化。LOD0 / LOD1 通过 Builder(lod=) 控制细分与细节跳过。
- 单位米，Z 向上，原点在底面中心。footprint 宽/深由 Builder(fw, fh) 决定，每边内缩 0.05 m。
- 环绕方向约定：每个环相对其前进方向逆时针（从前进方向看），因此侧面四边形 (A_k, A_k+1, B_k+1, B_k) 法线向外。
"""
import hashlib
import json
import math
import os

import bmesh
import bpy
from mathutils import Vector

RES_ROOT = r"E:\ResourceLibrary\materials"

# 本库可用的 CC0 包：键 → (目录名, 文件名前缀)
PACKS = {
    "painted016": ("acg_PaintedMetal016_2K", "PaintedMetal016_2K-JPG"),
    "metal032": ("acg_Metal032_2K", "Metal032_2K-JPG"),
    "metal064": ("acg_Metal064_2K", "Metal064_2K-JPG"),
    "solar003": ("acg_SolarPanel003_2K", "SolarPanel003_2K-JPG"),
    "concrete042c": ("acg_Concrete042C_2K", "Concrete042C_2K-JPG"),
    "corrugated009": ("acg_CorrugatedSteel009_2K", "CorrugatedSteel009_2K-JPG"),
}

# 材质槽（每台机器固定两个）
MAT_BODY = 0   # Metal032：银灰主体 / 结构（深色结构用 DARK 顶点色压暗）
MAT_RUST = 1   # Metal064：底座 / 裸露管线 / 锈蚀件

# 顶点色（乘在贴图上）
WHITE = (1.0, 1.0, 1.0, 1.0)
DARK = (0.24, 0.24, 0.25, 1.0)     # 深灰工业黑（窗口、结构压暗）
YELLOW = (1.0, 0.88, 0.05, 1.0)    # 柠檬黄信号（面积 ≤8%）
RUST = (0.55, 0.52, 0.50, 1.0)     # 锈灰压暗（Metal064 原色偏暖粉，压暗为深锈）
COL_LAYER = "Col"

SMOOTH_ANGLE_DEG = 50.0


class EFMesh:
    """按基元收集几何；finalize() 输出单个 Blender 对象（两个材质槽）。"""

    def __init__(self, lod, fw, fh, base_w, base_d):
        self.lod = lod
        self.fw = fw
        self.fh = fh
        self.W = fw - 0.10          # 每边内缩 0.05 m
        self.D = fh - 0.10
        self.hw = self.W / 2.0
        self.hd = self.D / 2.0
        # 尺寸缩放系数（以设计时的基准占地为 1.0；本轮 furnace=1.9, assembler=2.9）
        self.s = min(self.W, self.D) / min(base_w, base_d)
        self.nc = 24 if lod == 0 else 12    # 大回转体圆周段数
        self.nt = 12 if lod == 0 else 6     # 管 / 小球圆周段数
        self.nf = 3 if lod == 0 else 1      # 圆角弧段数
        self.nl = 6 if lod == 0 else 3      # 球节纬线层数
        self.bm = bmesh.new()
        self.clr = self.bm.loops.layers.color.new(COL_LAYER)
        self.n_skipped = 0

    # ---------- 底层：环 ----------
    def _rrect(self, cx, cy, z, w, d, r):
        """圆角矩形环（XY 平面，高度 z），逆时针。点数恒为 4*(nf+1)。"""
        hw, hd = w / 2.0, d / 2.0
        rr = max(0.004, min(r, hw, hd))
        seg = self.nf
        corners = (
            (hw - rr, -hd + rr, -90.0),
            (hw - rr, hd - rr, 0.0),
            (-hw + rr, hd - rr, 90.0),
            (-hw + rr, -hd + rr, 180.0),
        )
        out = []
        for ccx, ccy, a0 in corners:
            for i in range(seg + 1):
                a = math.radians(a0 + 90.0 * i / seg)
                out.append(Vector((cx + ccx + rr * math.cos(a), cy + ccy + rr * math.sin(a), z)))
        return out

    def _circle(self, cx, cy, z, r, n):
        return [Vector((cx + r * math.cos(2 * math.pi * k / n), cy + r * math.sin(2 * math.pi * k / n), z))
                for k in range(n)]

    def loft(self, rings, mat=MAT_BODY, col=WHITE, cap0=True, cap1=True):
        """环放样：rings 为等长点列表（自下/自始向上/前进）。"""
        bm = self.bm
        vr = [[bm.verts.new(tuple(p)) for p in ring] for ring in rings]
        n = len(vr[0])
        quads = []
        for i in range(len(vr) - 1):
            A, B = vr[i], vr[i + 1]
            for k in range(n):
                k2 = (k + 1) % n
                quads.append((A[k], A[k2], B[k2], B[k]))
        if cap0:
            quads.append(tuple(reversed(vr[0])))
        if cap1:
            quads.append(tuple(vr[-1]))
        for vs in quads:
            try:
                fc = bm.faces.new(vs)
            except ValueError:
                continue
            fc.material_index = mat
            for lp in fc.loops:
                lp[self.clr] = col

    # ---------- 基元 ----------
    def _skip(self, detail):
        if detail and self.lod > 0:
            self.n_skipped += 1
            return True
        return False

    def rloft(self, profile, cx=0.0, cy=0.0, mat=MAT_BODY, col=WHITE, detail=False):
        """圆角矩形截面放样。profile = [(z, w, d, r), ...] 自下而上。"""
        if self._skip(detail):
            return
        rings = [self._rrect(cx, cy, z, w, d, r) for (z, w, d, r) in profile]
        self.loft(rings, mat, col)

    def rbox(self, x0, x1, y0, y1, z0, z1, mat=MAT_BODY, col=WHITE, r=0.04, f=0.010, detail=False):
        """圆角长方体：竖棱半径 r，上下棱倒角 f（LOD1 不倒角）。"""
        if self._skip(detail):
            return
        w, d = x1 - x0, y1 - y0
        cx, cy = (x0 + x1) / 2.0, (y0 + y1) / 2.0
        r = max(r, f + 0.004)
        f = f if self.lod == 0 else 0.0
        f = min(f, w / 2 - 0.005, d / 2 - 0.005, (z1 - z0) / 4.0)
        if f > 0.0005:
            prof = [(z0, w - 2 * f, d - 2 * f, max(r - f, 0.004)),
                    (z0 + f, w, d, r),
                    (z1 - f, w, d, r),
                    (z1, w - 2 * f, d - 2 * f, max(r - f, 0.004))]
        else:
            prof = [(z0, w, d, r), (z1, w, d, r)]
        self.rloft(prof, cx, cy, mat, col)

    def lathe(self, prof, cx=0.0, cy=0.0, mat=MAT_BODY, col=WHITE, n=None, detail=False,
              cap0=True, cap1=True):
        """回转体：prof = [(r, z), ...] 自下而上。圆周段数 n 默认 self.nc。"""
        if self._skip(detail):
            return
        n = n or self.nc
        rings = [self._circle(cx, cy, z, r, n) for (r, z) in prof]
        self.loft(rings, mat, col, cap0, cap1)

    def cyl(self, cx, cy, z0, z1, r0, r1=None, mat=MAT_BODY, col=WHITE, n=None, detail=False):
        r1 = r0 if r1 is None else r1
        self.lathe([(r0, z0), (r1, z1)], cx, cy, mat, col, n=n, detail=detail)

    def ball(self, c, r, mat=MAT_BODY, col=WHITE, detail=False):
        """球节：纬线回转（端部为平封口）。"""
        if self._skip(detail):
            return
        cx, cy, cz = c
        nl = self.nl
        prof = []
        for i in range(nl + 1):
            th = math.pi * (i + 0.5) / (nl + 1)   # 不取极点，两端为平封口
            prof.append((r * math.sin(th), cz + r * math.cos(th)))
        self.lathe(prof, cx, cy, mat, col, n=self.nt, detail=False)

    def tube(self, pts, rad, mat=MAT_RUST, col=WHITE, detail=True):
        """沿折线扫掠的圆管（平行移动标架），两端封口。rad 可为标量或与 pts 等长的列表。"""
        if self._skip(detail):
            return
        P = [Vector(p) for p in pts]
        m = len(P)
        rads = [rad] * m if not isinstance(rad, (list, tuple)) else list(rad)
        T = []
        for i in range(m):
            if i == 0:
                t = P[1] - P[0]
            elif i == m - 1:
                t = P[-1] - P[-2]
            else:
                t = P[i + 1] - P[i - 1]
            T.append(t.normalized())
        ref = Vector((0, 0, 1)) if abs(T[0].z) < 0.9 else Vector((1, 0, 0))
        N = [T[0].cross(ref).normalized()]
        for i in range(1, m):
            v = N[-1] - T[i] * N[-1].dot(T[i])
            N.append(v.normalized())
        n = self.nt
        rings = []
        for i in range(m):
            B = T[i].cross(N[i]).normalized()
            ring = []
            for k in range(n):
                a = 2.0 * math.pi * k / n
                ring.append(P[i] + (N[i] * math.cos(a) + B * math.sin(a)) * rads[i])
            rings.append(ring)
        self.loft(rings, mat, col)

    def port(self, p, d, r=0.07, length=0.2, mat=MAT_RUST, col=WHITE, detail=True):
        """进/出料口：端部法兰 + 短管（detail）。d 为朝外单位向量（轴向）。"""
        if self._skip(detail):
            return
        d = Vector(d).normalized()
        p = Vector(p)
        q = p + d * length
        self.tube([tuple(p), tuple(q)], r, mat=mat, col=col, detail=False)

    # ---------- 收尾 ----------
    def finalize(self, obj_name, mats):
        """合并为单对象。mats = {MAT_BODY: Material, MAT_RUST: Material}。返回 Object。"""
        bm = self.bm
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
        bmesh.ops.triangulate(bm, faces=bm.faces[:])
        for f in bm.faces:
            f.smooth = True
        for e in bm.edges:
            if len(e.link_faces) == 2 and e.calc_face_angle() > math.radians(SMOOTH_ANGLE_DEG):
                e.smooth = False
        # bmesh → mesh 时颜色层会变成 BYTE_COLOR（已改变数值）。按面循环顺序记录线性浮点颜色，
        # 写回为 FLOAT_COLOR 属性（与 bmesh 的 loop 顺序一致，下方断言校验）。
        corner_cols = [tuple(lp[self.clr]) for f in bm.faces for lp in f.loops]
        me = bpy.data.meshes.new(obj_name + "_mesh")
        bm.to_mesh(me)
        bm.free()
        assert len(me.loops) == len(corner_cols), "loop count mismatch"
        if COL_LAYER in me.color_attributes:
            me.color_attributes.remove(me.color_attributes[COL_LAYER])
        ca = me.color_attributes.new(COL_LAYER, "FLOAT_COLOR", "CORNER")
        for i, c in enumerate(corner_cols):
            ca.data[i].color = c
        # 只保留一套顶点色，并设为激活/渲染色（glTF COLOR_0 取自激活色）
        me.color_attributes.active_color = ca
        me.color_attributes.render_color_index = 0
        ob = bpy.data.objects.new(obj_name, me)
        bpy.context.scene.collection.objects.link(ob)
        me.materials.append(mats[MAT_BODY])
        me.materials.append(mats[MAT_RUST])

        # UV：全部面一次 smart project，岛屿在 0–1 内互不重叠
        me.uv_layers.new(name="UVMap")
        bpy.ops.object.select_all(action="DESELECT")
        ob.select_set(True)
        bpy.context.view_layer.objects.active = ob
        bpy.ops.object.mode_set(mode="EDIT")
        bpy.ops.mesh.select_all(action="SELECT")
        bpy.ops.uv.smart_project(angle_limit=math.radians(66), island_margin=0.012,
                                 area_weight=0.0, correct_aspect=True, scale_to_bounds=False)
        bpy.ops.object.mode_set(mode="OBJECT")
        ob.select_set(False)
        return ob


# ---------- 材质 ----------
_MAT_CACHE = {}


def make_pbr_material(pack_key):
    """ResourceLibrary CC0 PBR：Color × 顶点色 Col（黄色信号）→ BaseColor；NormalGL / Roughness / Metalness。"""
    if pack_key in _MAT_CACHE:
        return _MAT_CACHE[pack_key]
    dir_name, base = PACKS[pack_key]
    d = os.path.join(RES_ROOT, dir_name)
    mat = bpy.data.materials.new("EF_" + base.split("_")[0])
    mat.use_nodes = True
    nt = mat.node_tree
    nodes, links = nt.nodes, nt.links
    nodes.clear()
    out = nodes.new("ShaderNodeOutputMaterial")
    bsdf = nodes.new("ShaderNodeBsdfPrincipled")
    links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])

    def tex(suffix, cs):
        img = bpy.data.images.load(os.path.join(d, base + suffix), check_existing=True)
        img.colorspace_settings.name = cs
        n = nodes.new("ShaderNodeTexImage")
        n.image = img
        return n

    c = tex("_Color.jpg", "sRGB")
    vc = nodes.new("ShaderNodeVertexColor")
    vc.layer_name = COL_LAYER
    mul = nodes.new("ShaderNodeMixRGB")
    mul.blend_type = "MULTIPLY"
    mul.inputs[0].default_value = 1.0
    links.new(c.outputs["Color"], mul.inputs[1])
    links.new(vc.outputs["Color"], mul.inputs[2])
    links.new(mul.outputs[0], bsdf.inputs["Base Color"])

    nrm = tex("_NormalGL.jpg", "Non-Color")
    nmap = nodes.new("ShaderNodeNormalMap")
    nmap.space = "TANGENT"
    links.new(nrm.outputs["Color"], nmap.inputs["Color"])
    links.new(nmap.outputs["Normal"], bsdf.inputs["Normal"])

    rough = tex("_Roughness.jpg", "Non-Color")
    links.new(rough.outputs["Color"], bsdf.inputs["Roughness"])
    met = tex("_Metalness.jpg", "Non-Color")
    links.new(met.outputs["Color"], bsdf.inputs["Metallic"])
    _MAT_CACHE[pack_key] = mat
    return mat


def make_machine_materials():
    return {MAT_BODY: make_pbr_material("metal032"), MAT_RUST: make_pbr_material("metal064")}


# ---------- 场景 / 统计 / 导出 ----------
def clear_objects():
    for ob in list(bpy.data.objects):
        bpy.data.objects.remove(ob, do_unlink=True)
    for me in list(bpy.data.meshes):
        if me.users == 0:
            bpy.data.meshes.remove(me)


def mesh_stats(ob):
    me = ob.data
    me.calc_loop_triangles()
    tris = len(me.loop_triangles)
    bm = bmesh.new()
    bm.from_mesh(me)
    nonmani = sum(1 for e in bm.edges if len(e.link_faces) > 2)
    boundary = sum(1 for e in bm.edges if len(e.link_faces) == 1)
    bm.free()
    xs = [v.co.x for v in me.vertices]
    ys = [v.co.y for v in me.vertices]
    zs = [v.co.z for v in me.vertices]
    bbox = [round(min(xs), 4), round(max(xs), 4), round(min(ys), 4), round(max(ys), 4),
            round(min(zs), 4), round(max(zs), 4)]
    size = [round(bbox[1] - bbox[0], 4), round(bbox[3] - bbox[2], 4), round(bbox[5] - bbox[4], 4)]
    # 黄色信号面积占比：仅统计侧面（|n_z|<0.7，排除顶/底封口与内部隐藏盖面），颜色取第一角点
    cl = me.color_attributes[COL_LAYER].data
    tot = 0.0
    yel = 0.0
    for poly in me.polygons:
        if abs(poly.normal.z) >= 0.7:
            continue
        a = poly.area
        tot += a
        c = cl[poly.loop_indices[0]].color
        if c[0] > 0.9 and c[1] > 0.8 and c[2] < 0.2:
            yel += a
    return {
        "tris": tris,
        "nonmanifold_edges": nonmani,
        "boundary_edges": boundary,
        "bbox_min_max_xyz": bbox,
        "size_xyz": size,
        "uv_present": bool(me.uv_layers),
        "material_slots": len(me.materials),
        "material_names": [m.name if m else None for m in me.materials],
        "yellow_area_ratio": round(yel / tot, 4) if tot > 0 else 0.0,
        "color_attributes": [a.name for a in me.color_attributes],
    }


def export_glb(ob, path):
    bpy.ops.object.select_all(action="DESELECT")
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    os.makedirs(os.path.dirname(path), exist_ok=True)
    bpy.ops.export_scene.gltf(
        filepath=path, export_format="GLB", use_selection=True,
        export_apply=False, export_yup=True, export_materials="EXPORT",
        export_vertex_color="MATERIAL", export_image_format="AUTO",
        export_texcoords=True, export_normals=True, export_keep_originals=False,
    )


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def write_json(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        json.dump(data, f, ensure_ascii=False, indent=1)
