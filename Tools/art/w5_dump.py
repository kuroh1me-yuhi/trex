# -*- coding: utf-8 -*-
"""W5 · 取证脚本：dump PP_Flat / M_GroundTerrain_S50 / _Flat 实例的当前状态。

无界面运行：
  "D:\\ue\\UE_5.8\\Engine\\Binaries\\Win64\\UnrealEditor-Cmd.exe" "E:\\gameset\\World.uproject" ^
      -ExecCmds="py exec(open(r'E:/gameset/Tools/art/w5_dump.py').read()); quit" ^
      -unattended -nosplash -nosound

产物：build/w5/dump.json
"""
import json
import os
import traceback

import unreal

OUT = r"E:/gameset/build/w5/dump.json"
EAL = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary

report = {"ok": True, "steps": []}


def log(msg):
    report["steps"].append(str(msg))
    unreal.log("[W5] " + str(msg))


def expr_info(mat, e):
    d = {"class": e.__class__.__name__, "name": e.get_name()}
    for prop in ("parameter_name", "default_value", "r", "g", "b", "code", "description",
                 "texture", "text", "const_a", "const_b"):
        try:
            v = e.get_editor_property(prop)
        except Exception:
            continue
        if isinstance(v, (int, float, str)):
            d[prop] = str(v)[:400] if isinstance(v, str) else v
        elif v is None:
            d[prop] = None
        else:
            try:
                d[prop] = str(v.get_path_name()) if hasattr(v, "get_path_name") else str(v)
            except Exception:
                d[prop] = "?"
    # 输入连接（UE 5.8 的 python 读不到 expression，只能读输入名/个数）
    try:
        d["inputs"] = [str(i.get_editor_property("input_name")) for i in e.get_editor_property("inputs")]
    except Exception:
        pass
    return d


def dump_material(path, max_expr=400):
    mat = EAL.load_asset(path)
    if mat is None:
        return {"missing": path}
    out = {"path": path, "class": mat.__class__.__name__,
           "parent": None, "expressions": [], "params": {}}
    try:
        parent = mat.get_editor_property("parent")
        out["parent"] = parent.get_path_name() if parent else None
    except Exception:
        pass
    try:
        n = MEL.get_num_material_expressions(mat)
        out["num_expressions"] = n
        # 只有材质（不是 MI）才有表达式
        if mat.__class__.__name__ in ("Material", "MaterialInstanceConstant") or n:
            for e in MEL.get_material_expressions(mat)[:max_expr]:
                out["expressions"].append(expr_info(mat, e))
    except Exception as exc:
        out["expr_error"] = str(exc)
    try:
        names = MEL.get_scalar_parameter_names(mat)
        fornm = {}
        for nm in names:
            try:
                fornm[str(nm)] = MEL.get_material_default_scalar_parameter_value(mat, nm)
            except Exception:
                fornm[str(nm)] = None
        out["params"]["scalars"] = fornm
    except Exception as exc:
        out["params"]["scalar_error"] = str(exc)
    try:
        out["params"]["textures"] = [str(x) for x in MEL.get_texture_parameter_names(mat)]
    except Exception as exc:
        out["params"]["texture_error"] = str(exc)
    try:
        out["params"]["vectors"] = [str(x) for x in MEL.get_vector_parameter_names(mat)]
    except Exception as exc:
        out["params"]["vector_error"] = str(exc)
    return out


def list_assets(dir_path, kind=None):
    try:
        return [str(a) for a in EAL.list_assets(dir_path, recursive=True)]
    except Exception as exc:
        return ["ERR " + str(exc)]


try:
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    report["pp_flat"] = dump_material("/Game/Environment/PostProcess/PP_Flat")
    report["ground_s50"] = dump_material("/Game/Environment/Materials/M_GroundTerrain_S50")
    report["ground_mi"] = dump_material(
        "/Game/Environment/Materials/Instances/MI_GroundTerrain_S50")
    report["ground_mi_flat"] = dump_material(
        "/Game/Environment/Materials/Instances/MI_GroundTerrain_S50_Flat")
    report["ground_mi_flat_named"] = dump_material(
        "/Game/Environment/Materials/Instances/MI_GroundTerrain_Flat")
    report["flat_instances"] = [a for a in list_assets("/Game/Environment")
                                if a.endswith("_Flat")]
    report["lut_assets"] = [a for a in list_assets("/Game/Environment/Textures/Atmosphere")
                            if "LUT" in a.upper()]
except Exception:
    report["ok"] = False
    log("FATAL " + traceback.format_exc())

with open(OUT, "w", encoding="utf-8") as f:
    json.dump(report, f, ensure_ascii=False, indent=1)
log("dump written %s" % OUT)
