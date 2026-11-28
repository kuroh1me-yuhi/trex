"""W3 assets: ground A/B snapshot + debug MIs for the tile-repeat isolation, and M_Grass_Dry.

Creates (idempotent):
  /Game/Environment/Materials/Instances/MI_GroundTerrain_S50_W3Before   (copy of shipped MI)
  .../Instances/MI_W3_NoNormal          DetailNormalStrength = 0
  .../Instances/MI_W3_NoMacro           MacroStrength = 0
  .../Instances/MI_W3_Tiling2           every layer tiling x2 (8-14 m)
  .../Instances/MI_W3_Tiling3           every layer tiling x3 (10-21 m)
  .../Instances/MI_W3_WhiteAlbedo       all albedo -> WhiteSquareTexture, normals -> FlatNormal
  .../Instances/MI_W3_FlatNormal        normals -> FlatNormal only
  /Game/Environment/Materials/M_Grass_Dry   duplicate of M_S28_grass_medium_01 with a
                                            VectorParameter "DryTint" multiplied into BaseColor
Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -ExecutePythonScript=Tools/art/w3_make_assets.py \
      -unattended -nullrhi -nosplash -stdout -abslog=build/w3/assets.log
"""
import json
import os

import unreal

PROJECT = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
OUT = PROJECT + "/build/w3/assets.json"
MAT = "/Game/Environment/Materials"
INST = MAT + "/Instances"
MEL = unreal.MaterialEditingLibrary
TAT = unreal.AssetToolsHelpers.get_asset_tools()
EAL = unreal.EditorAssetLibrary

REPORT = {"created": [], "skipped": [], "errors": []}

GROUND_LAYER_TILINGS = {
    "TilingMeadowMeters": 4.0,
    "TilingWeedsMeters": 6.5,
    "TilingDryMeters": 5.0,
    "TilingForestMeters": 7.0,
    "TilingSlopeMeters": 3.5,
    "TilingSandMeters": 6.0,
    "TilingRockMeters": 4.2,
    "TilingWetMeters": 5.5,
}
ALBEDO_TEX = ["T_meadow_D", "T_weeds_D", "T_dry_D", "T_forest_D", "T_wet_D", "T_sand_D",
              "T_slope_D", "T_rock_D"]
NORMAL_TEX = ["T_meadow_N", "T_weeds_N", "T_dry_N", "T_forest_N", "T_wet_N", "T_slope_N"]


def log(msg):
    print("W3ASSET " + str(msg))
    unreal.log("W3ASSET " + str(msg))


def load(path):
    return unreal.load_asset(path)


def duplicate(src, dst):
    if EAL.does_asset_exist(dst):
        return load(dst)
    asset = EAL.duplicate_asset(src, dst)
    if asset is None:
        raise RuntimeError("duplicate failed: %s -> %s" % (src, dst))
    return asset


def set_scalars(mi, values):
    for key, value in values.items():
        MEL.set_material_instance_scalar_parameter_value(mi, key, float(value))
    return values


def set_textures(mi, values):
    applied = {}
    for key, path in values.items():
        tex = load(path) if path else None
        if tex is None:
            REPORT["errors"].append("missing texture " + str(path))
            continue
        try:
            MEL.set_material_instance_texture_parameter_value(mi, key, tex)
            applied[key] = path
        except Exception as exc:  # noqa: BLE001
            REPORT["errors"].append("set texture %s: %r" % (key, exc))
    return applied


def build_ground():
    src = INST + "/MI_GroundTerrain_S50"
    before = duplicate(src, INST + "/MI_GroundTerrain_S50_W3Before")
    EAL.save_loaded_asset(before)
    REPORT["created"].append(INST + "/MI_GroundTerrain_S50_W3Before")

    base = load(INST + "/MI_GroundTerrain_S50")
    white = "/Engine/EngineResources/WhiteSquareTexture"
    flat = "/Engine/EngineMaterials/FlatNormal"

    plans = {
        "MI_W3_NoNormal": {"scalars": {"DetailNormalStrength": 0.0}},
        "MI_W3_NoMacro": {"scalars": {"MacroStrength": 0.0}},
        "MI_W3_Tiling2": {"scalars": {k: v * 2.0 for k, v in GROUND_LAYER_TILINGS.items()}},
        "MI_W3_Tiling3": {"scalars": {k: v * 3.0 for k, v in GROUND_LAYER_TILINGS.items()}},
        "MI_W3_WhiteAlbedo": {"textures": dict(
            [(k, white) for k in ALBEDO_TEX] + [(k, flat) for k in NORMAL_TEX])},
        "MI_W3_FlatNormal": {"textures": {k: flat for k in NORMAL_TEX}},
    }
    for name, plan in plans.items():
        path = INST + "/" + name
        if EAL.does_asset_exist(path):
            REPORT["skipped"].append(path)
            continue
        mi = duplicate(INST + "/MI_GroundTerrain_S50", path)
        if mi is None:
            continue
        if "scalars" in plan:
            set_scalars(mi, plan["scalars"])
        if "textures" in plan:
            set_textures(mi, plan["textures"])
        EAL.save_loaded_asset(mi)
        REPORT["created"].append(path)
        log("created " + name)


def build_grass_dry():
    src = "/Game/Realistic/Materials/S28/M_S28_grass_medium_01"
    dst = MAT + "/M_Grass_Dry"
    if EAL.does_asset_exist(dst):
        REPORT["skipped"].append(dst)
        return
    mat = duplicate(src, dst)
    if mat is None:
        return
    existing = {str(e.get_editor_property("parameter_name")) for e in
                MEL.get_material_expressions(mat)
                if "VectorParameter" in e.get_class().get_name()}
    tint = None
    for expr in MEL.get_material_expressions(mat):
        if "VectorParameter" in expr.get_class().get_name() and \
                str(expr.get_editor_property("parameter_name")) == "DryTint":
            tint = expr
            break
    if tint is None:
        tint = MEL.create_material_expression(mat, unreal.MaterialExpressionVectorParameter,
                                               -600, 900)
        tint.set_editor_property("parameter_name", "DryTint")
        tint.set_editor_property("default_value", unreal.LinearColor(1.0, 1.0, 1.0, 1.0))
        try:
            tint.set_editor_property("group", "Grass")
        except Exception:  # noqa: BLE001
            pass
    # insert Multiply(DryTint, whatever currently drives MP_BaseColor)
    base_src = MEL.get_material_property_input_node(mat, unreal.MaterialProperty.MP_BASE_COLOR)
    if base_src is None:
        REPORT["errors"].append("M_Grass_Dry: no MP_BaseColor input node")
        EAL.save_loaded_asset(mat)
        return
    mul = MEL.create_material_expression(mat, unreal.MaterialExpressionMultiply, -350, 700)
    outs = [str(o) for o in MEL.get_material_expression_output_names(base_src)] or [""]
    MEL.connect_material_expressions(base_src, outs[0] if outs else "", mul, "A")
    MEL.connect_material_expressions(tint, "", mul, "B")
    ok = MEL.connect_material_property(mul, "", unreal.MaterialProperty.MP_BASE_COLOR)
    MEL.recompile_material(mat)
    EAL.save_loaded_asset(mat)
    REPORT["created"].append(dst)
    log("created M_Grass_Dry (DryTint multiply into BaseColor, ok=%s)" % ok)


def main():
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    try:
        build_ground()
    except Exception as exc:  # noqa: BLE001
        REPORT["errors"].append("ground: " + repr(exc))
    try:
        build_grass_dry()
    except Exception as exc:  # noqa: BLE001
        REPORT["errors"].append("grass: " + repr(exc))
    with open(OUT, "w", encoding="utf-8") as fh:
        json.dump(REPORT, fh, indent=1, ensure_ascii=False)
    log("wrote " + OUT)


main()
