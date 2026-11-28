# -*- coding: utf-8 -*-
"""S39j 材质小工具：恢复 Tripo 材质的 Base Color 贴图真实颜色。

Tripo 材质结构是 `Mix(A=albedo 贴图, B=顶点色 COLOR_0)`，其中 B 全为纯白、
Factor 默认 0.5，于是 Base Color = 0.5*贴图 + 0.5*白 —— 渲染出来整体被冲淡
（白发发橄榄、绿靴发灰、白衣失去对比）。顶点色在 glTF/UE 里是按乘法生效且为
1.0，所以把 Factor 归零**只影响 Blender 出图**，能让验图与资产真实颜色一致。

用法：
    import s39_tex
    s39_tex.restore_base_color()
"""

import bpy


def restore_base_color(verbose=True):
    n = 0
    for o in bpy.context.scene.objects:
        if o.type != "MESH":
            continue
        for slot in o.material_slots:
            m = slot.material
            if not m or not m.use_nodes:
                continue
            used = set()
            for l in m.node_tree.links:
                if (
                    l.to_node.type == "BSDF_PRINCIPLED"
                    and l.to_socket.name == "Base Color"
                    and l.from_node.type == "MIX"
                ):
                    used.add(l.from_node.name)
            for name in used:
                nd = m.node_tree.nodes[name]
                # 只处理 Tripo 那种 "A 接 albedo 贴图" 的节点：A 若不是贴图，
                # 说明 A 本身就是个纯色（比如人体新造的肤色），归零会把肤色冲成白色。
                a_sock = nd.inputs.get("A")
                if not a_sock or not a_sock.is_linked:
                    continue
                if a_sock.links[0].from_node.type != "TEX_IMAGE":
                    continue
                for i in nd.inputs:
                    if i.name == "Factor" and not i.is_linked:
                        for v in (0.0, [0.0], (0.0,)):
                            try:
                                i.default_value = v
                                n += 1
                                break
                            except (TypeError, ValueError):
                                continue
    if verbose:
        print("DSH: DEFACTOR", n, flush=True)
    return n


def fix_skin_mix(objs):
    """修正 glTF 导入后的 BodySkin 出图偏差。

    现象：BodySkin 的 Base Color = Mix(MULTIPLY, fac=1, A=Color Attribute,
    B=肤色常量)。按 glTF 语义顶点色全 1.0，结果应等于 B（肤色）；但 Blender
    导入后渲染出**纯白身体**（实测：把 A 断开、A 给白色 → 立刻变回肤色）。
    所以出图前统一把「A 是顶点色、B 是常量色」的 Mix 的 A 断开并置白，
    让 Base Color 直接取常量肤色。只影响本机渲染，不动资产。

    返回修改的材质数。
    """
    n = 0
    for o in objs:
        if o.type != "MESH":
            continue
        for slot in o.material_slots:
            m = slot.material
            if not m or not m.use_nodes or m.name not in ("BodySkin",):
                continue
            nt = m.node_tree
            for mix in [x for x in nt.nodes if x.type == "MIX"]:
                a = mix.inputs.get("A")
                b = mix.inputs.get("B")
                if a is None or b is None:
                    continue
                if not a.is_linked:
                    continue
                if a.links[0].from_node.type != "VERTEX_COLOR":
                    continue
                if b.is_linked:
                    continue
                nt.links.remove(a.links[0])
                a.default_value = (1.0, 1.0, 1.0, 1.0)
                n += 1
    print("DSH: SKINFIX", n, flush=True)
    return n
