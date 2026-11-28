# -*- coding: utf-8 -*-
"""W0 Flat · 阶段 4：只修 Roughness 链上那个连不上的 Clamp。

UE 5.8 的 MaterialEditingLibrary 没法按 index 枚举节点（get_material_expression 不存在，
UMaterial.Expressions 也读不到），所以改用「从属性入口反向追」：
  Roughness 入口 → 我插入的 Lerp → 它的 B → Clamp → Clamp 的 input → Add
把 Add 直接接到 Lerp.B（Roughness 在着色器里本来就 saturate），Clamp 变成不可达节点即不参与编译。
"""
import json
import os

import unreal

OUT_DIR = r"E:/gameset/build/w0"
MEL = unreal.MaterialEditingLibrary
EAL = unreal.EditorAssetLibrary

report = {"ok": True, "steps": [], "masters": {}}


def log(msg):
    report["steps"].append(str(msg))
    unreal.log("[W0.4] " + str(msg))


def inp(expr, prop):
    try:
        return expr.get_editor_property(prop).get_editor_property("expression")
    except Exception:
        return None


def fix_roughness(mat, name):
    info = {}
    lerp = None
    try:
        lerp = MEL.get_material_property_input_node(mat, unreal.MaterialProperty.MP_ROUGHNESS)
    except Exception as exc:
        return {"error": "get input node: %s" % exc}
    if lerp is None:
        return {"error": "roughness not connected"}
    info["entry_class"] = lerp.__class__.__name__
    b = inp(lerp, "b")
    info["b_class"] = b.__class__.__name__ if b else None
    if b is not None and b.__class__.__name__ == "MaterialExpressionClamp":
        src = inp(b, "input")
        info["clamp_src"] = src.__class__.__name__ if src else None
        if src is not None:
            ok = MEL.connect_material_expressions(src, "", lerp, "B")
            info["relinked"] = bool(ok)
            try:
                MEL.delete_material_expression(mat, b)
                info["deleted"] = True
            except Exception as exc:
                info["deleted"] = str(exc)
        else:
            info["relinked"] = "clamp input empty"
    # 验证三条链都在
    for prop_name in ("MP_BASE_COLOR", "MP_ROUGHNESS", "MP_NORMAL"):
        try:
            node = MEL.get_material_property_input_node(mat, getattr(unreal.MaterialProperty, prop_name))
            info[prop_name] = node.__class__.__name__ if node else None
        except Exception as exc:
            info[prop_name] = "err %s" % exc
    MEL.recompile_material(mat)
    EAL.save_loaded_asset(mat, False)
    return info


MASTERS = [
    "/Game/Environment/Materials/M_GroundTerrain_S50",
    "/Game/Environment/Materials/M_VegCard_Master",
    "/Game/Environment/Water/M_Water_Ocean",
    "/Game/Environment/Props/M_Prop_Master",
]


def main():
    log("=== phase4 start ===")
    for m in MASTERS:
        mat = EAL.load_asset(m)
        if mat is None:
            log("missing %s" % m)
            continue
        try:
            report["masters"][m] = fix_roughness(mat, m)
        except Exception as exc:
            report["ok"] = False
            report["masters"][m] = {"crash": str(exc)}
        log("%s -> %s" % (m.split("/")[-1], report["masters"][m]))
    with open(os.path.join(OUT_DIR, "phase4.json"), "w") as fh:
        json.dump(report, fh, indent=1, ensure_ascii=False)
    log("=== phase4 done ok=%s ===" % report["ok"])


main()
