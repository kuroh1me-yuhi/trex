# -*- coding: utf-8 -*-
"""S41b 终末地风格机器：Blender 几何/材质共享库（在 blender.exe --background 内运行）。

设计要点
- 每台机器只有 1 个材质槽（图集材质 EF_Atlas_PBR）。图集 4096×2048，8 个 1024² 单元，
  单元内的材质 = CC0 包（见 build_atlas.py）。
- 几何按「单元（cell）」分桶：同一单元的基元合并为一个对象，单独 smart UV，再重映射到单元矩形。
- 所有尺寸单位米，Z 向上，原点在底面中心。
"""
import hashlib
import json
import math
import os
from collections import defaultdict

import bmesh
import bpy
from mathutils import Matrix, Vector

ATLAS_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "_cache", "atlas")

# 单元 → (列, 行)，UV 行 0=底部（v 0–0.5），行 1=顶部
CELLS = {
    "body": (0, 1), "frame": (1, 1), "pipe": (2, 1), "grille": (3, 1),
    "plinth": (0, 0), "signal": (1, 0), "hazard": (2, 0), "screen": (3, 0),
}
CELL_W = 0.25  # 4 列
CELL_H = 0.5   # 2 行


def _tri_count(bm):
    return sum(max(0, len(f.verts) - 2) for f in bm.faces)


class Builder:
    """按单元收集基元，最后统一 finalize 成 GLB 所需对象。"""

    def __init__(self, mid, fw, fh, lod=0, variant=""):
        self.mid = mid
        self.lod = lod
        self.variant = variant
        self.fw = fw
        self.fh = fh
        self.W = fw - 0.10          # 每边内缩 0.05 m
        self.D = fh - 0.10
        self.hw = self.W / 2.0
        self.hd = self.D / 2.0
        self.bms = defaultdict(bmesh.new)
        self.cuts = []              # (cell, (x0,x1,y0,y1,z0,z1)) 仅 LOD0 执行布尔切孔
        self.n_detail_skipped = 0

    def _seg(self, n):
        """LOD1 把圆周分段数减半（最少 6），用于满足 1500 三角预算。"""
        if self.lod > 0 and n >= 12:
            return max(6, n // 2)
        return n

    def _skip(self, detail):
        if detail and self.lod > 0:
            self.n_detail_skipped += 1
            return True
        return False

    # ---------- 基元 ----------
    def box(self, cell, x0, x1, y0, y1, z0, z1, bevel=0.0, seg=2, detail=False):
        if self._skip(detail):
            return
        if self.lod > 0:
            seg = 1  # LOD1：倒角段数减为 1
        bm = self.bms[cell]
        c = Vector(((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2))
        M = Matrix.Translation(c) @ Matrix.Diagonal(Vector((x1 - x0, y1 - y0, z1 - z0, 1.0)))
        res = bmesh.ops.create_cube(bm, size=1.0, matrix=M, calc_uvs=False)
        if bevel > 0:
            edges = list({e for v in res["verts"] for e in v.link_edges})
            bmesh.ops.bevel(bm, geom=edges, offset=bevel, offset_type="OFFSET",
                            segments=seg, profile=0.5, affect="EDGES", clamp_overlap=True)

    def cyl(self, cell, p0, d, r, h, n=12, r2=None, detail=False):
        """从 p0 沿 d 生长长度 h 的圆柱/圆锥（底半径 r，顶半径 r2）。"""
        if self._skip(detail):
            return
        bm = self.bms[cell]
        n = self._seg(n)
        d = Vector(d).normalized()
        c = Vector(p0) + d * (h / 2.0)
        rot = Vector((0, 0, 1)).rotation_difference(d).to_matrix().to_4x4()
        M = Matrix.Translation(c) @ rot
        bmesh.ops.create_cone(bm, cap_ends=True, cap_tris=False, segments=n,
                              radius1=r, radius2=(r if r2 is None else r2), depth=h,
                              matrix=M, calc_uvs=False)

    def sphere_like(self, cell, c, r, n=8, detail=False):
        """低面数球（用于接头）。"""
        if self._skip(detail):
            return
        bm = self.bms[cell]
        n = self._seg(n)
        bmesh.ops.create_uvsphere(bm, u_segments=n, v_segments=max(4, n // 2), radius=r,
                                  matrix=Matrix.Translation(Vector(c)), calc_uvs=False)

    def tube(self, cell, pts, r, n=10, detail=True):
        """沿折线的管（逐段平行移动标架），两端封口。"""
        if self._skip(detail):
            return
        bm = self.bms[cell]
        n = self._seg(n)
        P = [Vector(p) for p in pts]
        m = len(P)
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
        rings = []
        for i in range(m):
            b = T[i].cross(N[i]).normalized()
            ring = []
            for k in range(n):
                a = 2.0 * math.pi * k / n
                ring.append(bm.verts.new(P[i] + (N[i] * math.cos(a) + b * math.sin(a)) * r))
            rings.append(ring)
        for i in range(m - 1):
            A, B = rings[i], rings[i + 1]
            for k in range(n):
                k2 = (k + 1) % n
                try:
                    bm.faces.new((A[k], A[k2], B[k2], B[k]))
                except ValueError:
                    pass
        for ring in (rings[0], rings[-1]):
            try:
                bm.faces.new(ring)
            except ValueError:
                pass

    def flange(self, cell, p, d, r, t=0.03, n=12, detail=False):
        self.cyl(cell, p, d, r, t, n=n, detail=detail)

    def port(self, p, d, r=0.07, length=0.22, detail_pipe=True):
        """进/出料口：底法兰 + 短管 + 端法兰（管件在 pipe 单元，法兰在 frame 单元）。"""
        d = Vector(d).normalized()
        p = Vector(p)
        self.flange("frame", p, d, r * 1.6, t=0.035)
        end = p + d * length
        self.tube("pipe", [p, end], r, n=10, detail=detail_pipe)
        self.flange("frame", end, d, r * 1.6, t=0.03)

    def bolts_rect(self, cell, x0, x1, z0, z1, y, d=(0, -1, 0), r=0.02, h=0.016, inset=0.05):
        """面板四角 + 四边中点共 8 颗螺栓（detail）。"""
        xs = [x0 + inset, (x0 + x1) / 2, x1 - inset]
        zs = [z0 + inset, (z0 + z1) / 2, z1 - inset]
        for x in xs:
            for z in zs:
                if (x == xs[1]) and (z == zs[1]):
                    continue
                self.cyl(cell, (x, y, z), d, r, h, n=8, detail=True)

    def bolts_circle(self, cell, c, normal, r, n=8, rb=0.02, hb=0.016):
        """圆周螺栓：圆心 c，法向 normal，半径 r，n 颗（detail）。"""
        N = Vector(normal).normalized()
        u = N.orthogonal().normalized()
        v = N.cross(u).normalized()
        for k in range(n):
            a = 2.0 * math.pi * k / n
            p = Vector(c) + (u * math.cos(a) + v * math.sin(a)) * r
            self.cyl(cell, p, N, rb, hb, n=8, detail=True)

    def cut(self, cell, x0, x1, y0, y1, z0, z1):
        self.cuts.append((cell, (x0, x1, y0, y1, z0, z1)))

    # ---------- 收尾 ----------
    def finalize(self, out_name):
        objs = {}
        for cell, bm in list(self.bms.items()):
            if len(bm.verts) == 0:
                bm.free()
                continue
            me = bpy.data.meshes.new("EF_" + cell)
            bm.to_mesh(me)
            bm.free()
            ob = bpy.data.objects.new("EF_" + cell, me)
            bpy.context.scene.collection.objects.link(ob)
            objs[cell] = ob

        # 布尔切孔（LOD0）
        if self.lod == 0:
            for cell, (x0, x1, y0, y1, z0, z1) in self.cuts:
                if cell not in objs:
                    continue
                ob = objs[cell]
                cut_bm = bmesh.new()
                c = Vector(((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2))
                M = Matrix.Translation(c) @ Matrix.Diagonal(Vector((x1 - x0, y1 - y0, z1 - z0, 1.0)))
                bmesh.ops.create_cube(cut_bm, size=1.0, matrix=M, calc_uvs=False)
                cme = bpy.data.meshes.new("cutter")
                cut_bm.to_mesh(cme)
                cut_bm.free()
                cob = bpy.data.objects.new("cutter", cme)
                bpy.context.scene.collection.objects.link(cob)
                bpy.context.view_layer.objects.active = ob
                mod = ob.modifiers.new("cut", "BOOLEAN")
                mod.object = cob
                mod.operation = "DIFFERENCE"
                mod.solver = "EXACT"
                bpy.ops.object.modifier_apply(modifier=mod.name)
                bpy.data.objects.remove(cob, do_unlink=True)

        # 平滑：二面角 > 35° 的边设为硬边
        for cell, ob in objs.items():
            bm = bmesh.new()
            bm.from_mesh(ob.data)
            bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
            for f in bm.faces:
                f.smooth = True
            for e in bm.edges:
                if len(e.link_faces) == 2 and e.calc_face_angle() > math.radians(35):
                    e.smooth = False
            bm.to_mesh(ob.data)
            bm.free()

        # 每个单元：smart UV → 重映射到单元矩形
        for cell, ob in objs.items():
            me = ob.data
            if not me.uv_layers:
                me.uv_layers.new(name="UVMap")
            bpy.context.view_layer.objects.active = ob
            ob.select_set(True)
            bpy.ops.object.mode_set(mode="EDIT")
            bpy.ops.mesh.select_all(action="SELECT")
            bpy.ops.uv.smart_project(angle_limit=math.radians(66), island_margin=0.01,
                                     area_weight=0.0, correct_aspect=True, scale_to_bounds=False)
            bpy.ops.object.mode_set(mode="OBJECT")
            c, r = CELLS[cell]
            u0, v0 = c * CELL_W, r * CELL_H
            for lp in me.uv_layers.active.data:
                u, v = lp.uv[0], lp.uv[1]
                lp.uv = (u0 + (u * 0.98 + 0.01) * CELL_W, v0 + (v * 0.98 + 0.01) * CELL_H)
            ob.select_set(False)

        # 三角化
        for cell, ob in objs.items():
            bm = bmesh.new()
            bm.from_mesh(ob.data)
            bmesh.ops.triangulate(bm, faces=bm.faces[:])
            bm.to_mesh(ob.data)
            bm.free()

        # 合并为一个对象
        bpy.ops.object.select_all(action="DESELECT")
        first = None
        for ob in objs.values():
            ob.select_set(True)
            first = first or ob
        bpy.context.view_layer.objects.active = first
        if len(objs) > 1:
            bpy.ops.object.join()
        main = bpy.context.view_layer.objects.active
        main.name = out_name
        main.data.name = out_name + "_mesh"
        main.data.materials.clear()
        main.data.materials.append(make_atlas_material())
        return main


_MAT = None


def make_atlas_material():
    """单一图集材质：BaseColor / Normal(OpenGL) / ORM(G=粗糙度,B=金属) / Emission(屏幕青光)。"""
    global _MAT
    if _MAT is not None and _MAT.name in bpy.data.materials:
        return _MAT
    mat = bpy.data.materials.new("EF_Atlas_PBR")
    mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])

    def img(fname, cs):
        im = bpy.data.images.load(os.path.join(ATLAS_DIR, fname), check_existing=True)
        im.colorspace_settings.name = cs
        return im

    n_bc = nt.nodes.new("ShaderNodeTexImage")
    n_bc.image = img("atlas_basecolor.jpg", "sRGB")
    nt.links.new(n_bc.outputs["Color"], bsdf.inputs["Base Color"])

    n_nm = nt.nodes.new("ShaderNodeTexImage")
    n_nm.image = img("atlas_normal.jpg", "Non-Color")
    nmap = nt.nodes.new("ShaderNodeNormalMap")
    nmap.space = "TANGENT"
    nt.links.new(n_nm.outputs["Color"], nmap.inputs["Color"])
    nt.links.new(nmap.outputs["Normal"], bsdf.inputs["Normal"])

    n_orm = nt.nodes.new("ShaderNodeTexImage")
    n_orm.image = img("atlas_orm.jpg", "Non-Color")
    sep = nt.nodes.new("ShaderNodeSeparateColor")
    nt.links.new(n_orm.outputs["Color"], sep.inputs[0])
    nt.links.new(sep.outputs[1], bsdf.inputs["Roughness"])   # Green = roughness
    nt.links.new(sep.outputs[2], bsdf.inputs["Metallic"])    # Blue = metallic

    n_em = nt.nodes.new("ShaderNodeTexImage")
    n_em.image = img("atlas_emission.jpg", "sRGB")
    nt.links.new(n_em.outputs["Color"], bsdf.inputs["Emission Color"])
    bsdf.inputs["Emission Strength"].default_value = 1.0
    bsdf.inputs["Specular IOR Level"].default_value = 0.5
    _MAT = mat
    return mat


def clear_objects():
    for ob in list(bpy.data.objects):
        bpy.data.objects.remove(ob, do_unlink=True)


def mesh_stats(ob):
    """LOD 统计：三角数、包围盒、非流形边（>2 面）、边界边。"""
    bm = bmesh.new()
    bm.from_mesh(ob.data)
    tris = _tri_count(bm)
    nonmani = sum(1 for e in bm.edges if len(e.link_faces) > 2)
    boundary = sum(1 for e in bm.edges if len(e.link_faces) == 1)
    bm.free()
    xs = [v.co.x for v in ob.data.vertices]
    ys = [v.co.y for v in ob.data.vertices]
    zs = [v.co.z for v in ob.data.vertices]
    bbox = [round(min(xs), 4), round(max(xs), 4), round(min(ys), 4), round(max(ys), 4),
            round(min(zs), 4), round(max(zs), 4)]
    return {"tris": tris, "nonmanifold_edges": nonmani, "boundary_edges": boundary,
            "bbox_min_max_xyz": bbox,
            "size_xyz": [round(bbox[1] - bbox[0], 4), round(bbox[3] - bbox[2], 4), round(bbox[5] - bbox[4], 4)],
            "uv_present": bool(ob.data.uv_layers), "material_slots": len(ob.data.materials)}


def export_glb(ob, path):
    bpy.ops.object.select_all(action="DESELECT")
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    os.makedirs(os.path.dirname(path), exist_ok=True)
    bpy.ops.export_scene.gltf(
        filepath=path, export_format="GLB", use_selection=True,
        export_apply=False, export_yup=True, export_materials="EXPORT",
        export_image_format="AUTO", export_texcoords=True, export_normals=True,
        export_keep_originals=False,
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
