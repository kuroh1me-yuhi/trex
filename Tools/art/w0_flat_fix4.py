# -*- coding: utf-8 -*-
"""W0 Flat · 阶段 5：彻底修掉 Roughness 链上连不上的 Clamp。

诊断结论（phase4）：UE 5.8 的 Python 读不到 FExpressionInput.expression（返回 None），
MaterialEditingLibrary 也没有按 index 取节点的 API，所以「从属性入口反向追到 Clamp 的输入源」
这条路走不通。改用一个不需要读连接的等价做法：

  Lerp(A=原 Roughness, B=?, Alpha=FlatAmount) 的 B 直接接一个 Constant(0.9)
  → Clamp 变成不可达节点，不参与翻译，也就不会再报 "Missing Clamp input"；
  → Alpha=0（写实档）时 Lerp 输出仍是 A，即改动前的原值，逐像素无变化。

另外把 PP_Flat / LUT 的状态复核一遍，写进 phase5.json。
"""
import json
import os
import traceback

import unreal

OUT_DIR = r"E:/gameset/build/w0"
MEL = unreal.MaterialEditingLibrary
EAL = unreal.EditorAssetLibrary

report = {"ok": True, "steps": [], "masters": {}, "assets": {}}


def log(msg):
    report["steps"].append(str(msg))
    unreal.log("[W0.5] " + str(msg))


def fix_roughness(mat):
    info = {}
    lerp = None
    try:
        lerp = MEL.get_material_property_input_node(mat, unreal.MaterialProperty.MP_ROUGHNESS)
    except Exception as exc:
        return {"error": str(exc)}
    if lerp is None:
        return {"error": "roughness not connected"}
    info["entry"] = lerp.__class__.__name__
    if lerp.__class__.__name__ != "MaterialExpressionLinearInterpolate":
        info["note"] = "entry is not our lerp, left alone"
        return info

    flat = MEL.create_material_expression(mat, unreal.MaterialExpressionConstant, 1120, 1500)
    flat.set_editor_property("r", 0.9)
    ok = False
    for pin in ("B", ""):
        try:
            if MEL.connect_material_expressions(flat, "", lerp, pin):
                info["connected_pin"] = pin or "(first)"
                ok = True
                break
        except Exception as exc:
            info["connect_err_%s" % (pin or "first")] = str(exc)
    info["replaced_b"] = ok
    # 诊断：把「本想删掉、现在已不可达」的节点数记一下（删不掉也无害）
    try:
        before = MEL.get_num_material_expressions(mat)
        info["expressions"] = before
    except Exception:
        pass
    MEL.recompile_material(mat)
    EAL.save_loaded_asset(mat, False)
    return info


MASTERS = [
    "/Game/Environment/Materials/M_GroundTerrain_S50",
    "/Game/Environment/Materials/M_VegCard_Master",
    "/Game/Environment/Water/M_Water_Ocean",
    "/Game/Environment/Props/M_Prop_Master",
]


def check_assets():
    out = {}
    lut = EAL.load_asset("/Game/Environment/Textures/Atmosphere/LUT/T_LUT_E3_Flat")
    if lut is None:
        out["lut"] = "MISSING"
    else:
        out["lut"] = {
            "srgb": str(lut.get_editor_property("srgb")),
            "lod_group": str(lut.get_editor_property("lod_group")),
            "mip_gen": str(lut.get_editor_property("mip_gen_settings")),
            "compression": str(lut.get_editor_property("compression_settings")),
            "address_x": str(lut.get_editor_property("address_x")),
            "address_y": str(lut.get_editor_property("address_y")),
        }
    pp = EAL.load_asset("/Game/Environment/PostProcess/PP_Flat")
    if pp is None:
        out["pp_flat"] = "MISSING"
    else:
        out["pp_flat"] = {
            "domain": str(pp.get_editor_property("material_domain")),
            "blendable_location": str(pp.get_editor_property("blendable_location")),
            "expressions": MEL.get_num_material_expressions(pp),
        }
    # 每个母材质的 FlatAmount 默认值
    for m in MASTERS:
        mat = EAL.load_asset(m)
        if mat is not None:
            try:
                v = MEL.get_material_default_scalar_parameter_value(mat, "FlatAmount")
                out[m.split("/")[-1]] = {"FlatAmount_default": float(v)}
            except Exception as exc:
                out[m.split("/")[-1]] = {"FlatAmount_default": "err %s" % exc}
    return out


def main():
    log("=== phase5 start ===")
    for m in MASTERS:
        mat = EAL.load_asset(m)
        if mat is None:
            log("missing %s" % m)
            continue
        try:
            report["masters"][m] = fix_roughness(mat)
        except Exception:
            report["ok"] = False
            report["masters"][m] = {"crash": traceback.format_exc()}
        log("%s -> %s" % (m.split("/")[-1], report["masters"][m]))
    try:
        report["assets"] = check_assets()
        log("assets -> %s" % report["assets"])
    except Exception:
        report["ok"] = False
        log("check_assets crashed: %s" % traceback.format_exc())
    with open(os.path.join(OUT_DIR, "phase5.json"), "w") as fh:
        json.dump(report, fh, indent=1, ensure_ascii=False)
    log("=== PHASE5-MARK-END ===")


main()
