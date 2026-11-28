# -*- coding: utf-8 -*-
"""S39j v9：人体 + 5 件穿戴 + 5 组道具 的装配复核（四视图 + 材质诊断）。

人体 char_body_full.glb 自带 face/hair/legs/arm_skin，导入 char_full_parts.glb
后要把这四组隐藏，只留穿戴与道具，否则同位置双面打架。

用法
----
    blender -b --factory-startup --python Tools/art/s39_assembly.py -- --stage all
    --views front,q34,left,back  指定视图（默认四视图）
"""

import bpy
import os
import sys
from mathutils import Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

PARTS = r"E:\gameset\Art\TripoAssets\S39\parts"
BODY = os.path.join(PARTS, "char_body_full.glb")
WEAR = os.path.join(PARTS, "char_full_parts.glb")
BODY_GROUPS = {"face", "hair", "legs", "arm_skin"}

ARGV = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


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
    for suf in (".001", ".002", ".003"):
        if n.endswith(suf):
            n = n[: -len(suf)]
    return n.replace("part_", "")


bpy.ops.wm.read_factory_settings(use_empty=True)

bpy.ops.import_scene.gltf(filepath=BODY)
for o in bpy.context.scene.objects:
    if o.type == "MESH":
        o.name = "person_body"

bpy.ops.import_scene.gltf(filepath=WEAR)
wear = []
for o in list(bpy.context.scene.objects):
    if o.type != "MESH":
        continue
    if o.name == "person_body":
        # 第一趟导入的人体，不能被当成穿戴件隐藏
        continue
    n = base_name(o)
    if n in BODY_GROUPS:
        o.hide_render = True
        o.hide_viewport = True
    else:
        wear.append(n)
ONLY = arg("only", "all")
if ONLY == "body":
    for o in list(bpy.context.scene.objects):
        if o.type == "MESH" and base_name(o) in wear:
            o.hide_render = True
            o.hide_viewport = True
elif ONLY == "wear":
    for o in list(bpy.context.scene.objects):
        if o.type == "MESH" and o.name == "person_body":
            o.hide_render = True
            o.hide_viewport = True
log("WEAR", sorted(set(wear)), "ONLY", ONLY)

# ---- 贴图还原：Tripo 材质的 Base Color = Mix(A=albedo 贴图, B=顶点色)，
# B 是纯白 COLOR_0，Factor 默认 0.5 → 整体被冲淡一半（头发发橄榄、靴子发灰）。
# 顶点色对 glTF/UE 是乘法且全为 1.0，所以把 Factor 归零只影响本机渲染，
# 让 Blender 出图与资产真实颜色一致。
if arg("defactor", "1") == "1":
    _n = 0
    for _o in bpy.context.scene.objects:
        if _o.type != "MESH":
            continue
        for _slot in _o.material_slots:
            _m = _slot.material
            if not _m or not _m.use_nodes:
                continue
            _used = set()
            for _l in _m.node_tree.links:
                if _l.to_node.type == "BSDF_PRINCIPLED" and _l.to_socket.name == "Base Color":
                    if _l.from_node.type == "MIX":
                        _used.add(_l.from_node.name)
            for _name in _used:
                _nd = _m.node_tree.nodes[_name]
                # 只处理「A 是贴图」的 Mix；BodySkin 的 A 是顶点色，
                # 把它的 Factor 归零会让肤色被冲成白色。
                _a = _nd.inputs.get("A")
                if _a is None or not _a.is_linked:
                    continue
                if _a.links[0].from_node.type != "TEX_IMAGE":
                    continue
                for _i in _nd.inputs:
                    if _i.name == "Factor" and not _i.is_linked:
                        for _v in (0.0, [0.0], (0.0,)):
                            try:
                                _i.default_value = _v
                                break
                            except (TypeError, ValueError):
                                continue
                        _n += 1
    log("DEFACTOR", _n)

# ---- 肤色修正：BodySkin 的 Base Color = Mix(A=顶点色, B=肤色常量)。顶点色全 1.0，
# 按 glTF 语义结果应等于肤色，但 Blender 导入后渲染成**纯白身体**；把 A 断开置白
# 就立刻恢复肤色（对照 dbg_v1_front.png）。只影响本机出图，不动资产。
if arg("skinfix", "1") == "1":
    try:
        from s39_tex import fix_skin_mix
        fix_skin_mix([o for o in bpy.context.scene.objects if o.type == "MESH"])
    except Exception as exc:  # noqa: BLE001
        log("SKINFIX_FAIL", type(exc).__name__, str(exc))

# ---- 材质诊断：找出贴图被顶点色/Mix 稀释的情况 ----
for o in bpy.context.scene.objects:
    if o.type != "MESH" or o.hide_render:
        continue
    for slot in o.material_slots:
        m = slot.material
        if not m or not m.use_nodes:
            continue
        for nd in m.node_tree.nodes:
            if nd.type != "MIX":
                continue
            ins = {i.name: i for i in nd.inputs}
            fac = ins.get("Factor")
            a = ins.get("A")
            b = ins.get("B")
            if not fac or not a or not b:
                continue
            def _fmt(sock):
                if sock.is_linked:
                    return "linked:%s" % sock.links[0].from_node.type
                v = sock.default_value
                try:
                    return "%.3f" % float(v)
                except (TypeError, ValueError):
                    try:
                        return "(" + ",".join("%.3f" % float(x) for x in v) + ")"
                    except TypeError:
                        return str(v)

            log(
                "MIX",
                base_name(o),
                "type=%s datatype=%s" % (nd.type, getattr(nd, "data_type", "-")),
                "fac=" + _fmt(fac),
                "A=" + _fmt(a),
                "B=" + _fmt(b),
            )
        break

sc = bpy.context.scene
sc.render.engine = "BLENDER_EEVEE_NEXT"
try:
    sc.eevee.taa_render_samples = 32
except Exception:
    pass
sc.view_settings.view_transform = "AgX"
sc.view_settings.look = "AgX - Medium High Contrast"
sc.view_settings.exposure = -0.90
if sc.world is None:
    sc.world = bpy.data.worlds.new("W")
sc.world.use_nodes = True
bg = sc.world.node_tree.nodes["Background"]
bg.inputs[0].default_value = (0.60, 0.62, 0.66, 1.0)
bg.inputs[1].default_value = 1.0

cd = bpy.data.cameras.new("Cam")
cd.type = "ORTHO"
cam = bpy.data.objects.new("Cam", cd)
sc.collection.objects.link(cam)
sc.camera = cam
for nm, loc, en, sz, col in [
    ("key", Vector((2.6, -2.2, 3.0)), 38, 4.0, (1.0, 0.97, 0.92)),
    ("fill", Vector((-2.8, -1.8, 1.3)), 14, 5.0, (0.86, 0.90, 1.0)),
    ("rim", Vector((-1.0, 2.8, 2.3)), 26, 4.0, (0.95, 0.96, 1.0)),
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

VIEWS = {
    "front": (1.0, 0.0, 0.06),
    "q34": (0.80, -0.62, 0.10),
    "left": (0.0, -1.0, 0.06),
    "right": (0.0, 1.0, 0.06),
    "back": (-1.0, 0.0, 0.06),
}


def shot(path, view, w=900, h=1100, pad=1.10):
    sc.render.resolution_x = w
    sc.render.resolution_y = h
    pts = []
    for o in sc.objects:
        if o.type != "MESH" or o.hide_render:
            continue
        for c2 in o.bound_box:
            pts.append(o.matrix_world @ Vector(c2))
    lo = Vector((min(p.x for p in pts), min(p.y for p in pts), min(p.z for p in pts)))
    hi = Vector((max(p.x for p in pts), max(p.y for p in pts), max(p.z for p in pts)))
    ctr = (lo + hi) / 2.0
    cam.location = ctr + Vector(VIEWS[view]).normalized() * 14.0
    fwd = (ctr - cam.location).normalized()
    up_hint = Vector((0.0, 0.0, 1.0))
    if abs(fwd.dot(up_hint)) > 0.98:
        up_hint = Vector((0.0, 1.0, 0.0))
    right = fwd.cross(up_hint).normalized()
    up = right.cross(fwd).normalized()
    hs = [(p - ctr).dot(right) for p in pts]
    vs = [(p - ctr).dot(up) for p in pts]
    # 把相机中心挪到投影后的真实中心，避免 bbox 偏心
    ctr = ctr + right * ((max(hs) + min(hs)) / 2.0) + up * ((max(vs) + min(vs)) / 2.0)
    w_ext = max(hs) - min(hs)
    v_ext = max(vs) - min(vs)
    # Blender 的 ortho_scale 对应的是**长边**
    if w >= h:
        need = max(w_ext, v_ext * (w / float(h)))
    else:
        need = max(v_ext, w_ext * (h / float(w)))
    cam.location = ctr + Vector(VIEWS[view]).normalized() * 14.0
    cam.rotation_euler = (ctr - cam.location).to_track_quat("-Z", "Y").to_euler()
    cam.data.ortho_scale = need * pad
    sc.render.filepath = path
    bpy.ops.render.render(write_still=True)
    log("RENDER", path, "ortho=%.3f" % cam.data.ortho_scale)


views = [v.strip() for v in arg("views", "front,q34,left,back").split(",") if v.strip()]
for v in views:
    prefix = "" if ONLY == "all" else ONLY + "_"
    shot(os.path.join(PARTS, "%sassembled_%s.png" % (prefix, v)), v)
log("DONE")
