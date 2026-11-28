"""E6 probe: WorldAligned* material function paths, current S50 MI parameters, and a
snapshot copy of the pre-E6 material/instance used as the A/B "before" asset.

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -ExecutePythonScript=Tools/art/e6_probe.py \
      -unattended -nullrhi -nosplash -stdout -abslog=build/e6/probe.log
"""
import json
import os
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
OUT = PROJECT_DIR + "/build/e6/probe.json"
MAT = "/Game/Environment/Materials"
INST = MAT + "/Instances"
MEL = unreal.MaterialEditingLibrary

DATA = {"ok": False, "wal": {}, "duplicate": {}, "materials": {}, "errors": []}


def log(msg):
    print("E6_PROBE " + str(msg))
    unreal.log("E6_PROBE " + str(msg))


CANDIDATES_TEX = [
    "/Engine/Functions/Engine_MaterialFunctions01/Texturing/WorldAlignedTexture.WorldAlignedTexture",
    "/Engine/Functions/Engine_MaterialFunctions02/WorldAlignedTexture.WorldAlignedTexture",
    "/Engine/Functions/Engine_MaterialFunctions02/Utility/WorldAlignedTexture.WorldAlignedTexture",
    "/Engine/Functions/Engine_MaterialFunctions03/Texturing/WorldAlignedTexture.WorldAlignedTexture",
]
CANDIDATES_NRM = [
    "/Engine/Functions/Engine_MaterialFunctions01/Texturing/WorldAlignedNormal.WorldAlignedNormal",
    "/Engine/Functions/Engine_MaterialFunctions02/WorldAlignedNormal.WorldAlignedNormal",
    "/Engine/Functions/Engine_MaterialFunctions02/Texturing/WorldAlignedNormal.WorldAlignedNormal",
    "/Engine/Functions/Engine_MaterialFunctions03/Texturing/WorldAlignedNormal.WorldAlignedNormal",
]


def probe_functions():
    for kind, paths in (("texture", CANDIDATES_TEX), ("normal", CANDIDATES_NRM)):
        for path in paths:
            asset = unreal.load_asset(path)
            if asset is not None:
                DATA["wal"][kind] = path
                break
    # outputs/inputs of whatever we found, taken from a throwaway material graph
    tmp = unreal.load_asset(MAT + "/M_GroundTerrain_S50")
    for kind, path in DATA["wal"].items():
        try:
            fake = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
                "M_E6ProbeTmp", MAT, unreal.Material, unreal.MaterialFactoryNew())
            node = MEL.create_material_expression(
                fake, unreal.MaterialExpressionMaterialFunctionCall, 0, 0)
            node.set_editor_property("material_function", unreal.load_asset(path))
            DATA["wal"][kind + "_inputs"] = [
                str(x) for x in MEL.get_material_expression_input_names(node)]
            DATA["wal"][kind + "_outputs"] = [
                str(x) for x in MEL.get_material_expression_output_names(node)]
            MEL.delete_all_material_expressions(fake)
            unreal.EditorAssetLibrary.delete_asset(MAT + "/M_E6ProbeTmp")
        except Exception as exc:  # noqa: BLE001
            DATA["wal"][kind + "_pins_error"] = repr(exc)
    return tmp


def dump_mi(path):
    mi = unreal.load_asset(path)
    if not isinstance(mi, unreal.MaterialInstanceConstant):
        return {"error": "not an MI: %s" % path}
    out = {"parent": None, "scalars": {}, "vectors": {}, "textures": {}}
    parent = mi.get_editor_property("parent")
    out["parent"] = parent.get_path_name() if parent else None
    for value in (mi.get_editor_property("scalar_parameter_values") or []):
        info = value.get_editor_property("parameter_info")
        out["scalars"][str(info.get_editor_property("name"))] = round(
            float(value.get_editor_property("parameter_value")), 4)
    for value in (mi.get_editor_property("vector_parameter_values") or []):
        info = value.get_editor_property("parameter_info")
        c = value.get_editor_property("parameter_value")
        out["vectors"][str(info.get_editor_property("name"))] = [
            round(c.r, 3), round(c.g, 3), round(c.b, 3), round(c.a, 3)]
    for value in (mi.get_editor_property("texture_parameter_values") or []):
        info = value.get_editor_property("parameter_info")
        tex = value.get_editor_property("parameter_value")
        out["textures"][str(info.get_editor_property("name"))] = tex.get_path_name() if tex else None
    return out


def duplicate_before():
    src_mat = MAT + "/M_GroundTerrain_S50"
    dst_mat = MAT + "/M_GroundTerrain_S50_E6Before"
    src_mi = INST + "/MI_GroundTerrain_S50"
    dst_mi = INST + "/MI_GroundTerrain_S50_E6Before"
    try:
        if unreal.EditorAssetLibrary.does_asset_exist(dst_mat) and \
                unreal.EditorAssetLibrary.does_asset_exist(dst_mi):
            DATA["duplicate"] = {"state": "exists", "material": dst_mat, "mi": dst_mi}
            log("before snapshot already exists")
            return
        mat_copy = unreal.EditorAssetLibrary.duplicate_asset(src_mat, dst_mat)
        mi_copy = unreal.EditorAssetLibrary.duplicate_asset(src_mi, dst_mi)
        if mat_copy is None or mi_copy is None:
            DATA["errors"].append("duplicate_asset returned None")
            return
        MEL.set_material_instance_parent(mi_copy, mat_copy)
        unreal.EditorAssetLibrary.save_loaded_asset(mat_copy)
        unreal.EditorAssetLibrary.save_loaded_asset(mi_copy)
        DATA["duplicate"] = {"state": "created", "material": dst_mat, "mi": dst_mi}
        log("created %s + %s" % (dst_mat, dst_mi))
    except Exception:  # noqa: BLE001
        DATA["errors"].append("duplicate: " + traceback.format_exc())


def main():
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    master = probe_functions()
    DATA["materials"]["M_GroundTerrain_S50_expressions"] = (
        len(MEL.get_material_expressions(master)) if master else -1)
    DATA["mi_s50"] = dump_mi(INST + "/MI_GroundTerrain_S50")
    DATA["mi_e2a"] = dump_mi(INST + "/MI_GroundTerrain_E2a")
    DATA["prop_master_params"] = {}
    pm = unreal.load_asset("/Game/Environment/Props/M_Prop_Master")
    if isinstance(pm, unreal.Material):
        names = []
        for expr in MEL.get_material_expressions(pm):
            try:
                names.append([expr.get_class().get_name(),
                              str(expr.get_editor_property("parameter_name"))])
            except Exception:  # noqa: BLE001
                continue
        DATA["prop_master_params"] = names
    DATA["mi_moss"] = dump_mi(
        "/Game/Environment/Props/forest_american_ground_mossy_mixed_medium/"
        "MI_forest_american_ground_mossy_mixed_medium")
    duplicate_before()
    DATA["ok"] = not DATA["errors"]


try:
    main()
except Exception:  # noqa: BLE001
    DATA["errors"].append(traceback.format_exc())
finally:
    try:
        with open(OUT, "w", encoding="utf-8") as handle:
            json.dump(DATA, handle, indent=1, ensure_ascii=False, default=str)
        log("report -> %s ok=%s errors=%d" % (OUT, DATA["ok"], len(DATA["errors"])))
    except Exception:  # noqa: BLE001
        pass
