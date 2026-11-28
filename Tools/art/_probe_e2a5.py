"""E2a probe 5: UMaterial property names + expression classes needed by the E2a masters."""
import json

import unreal

OUT = unreal.Paths.project_dir().replace("\\", "/").rstrip("/") + "/build/e2a/probe5.json"
DATA = {}

mat = unreal.load_asset("/Game/Art/Materials/M_Ground")
if isinstance(mat, unreal.Material):
    names = []
    for prop in dir(unreal.Material):
        if prop.startswith("_"):
            continue
        try:
            mat.get_editor_property(prop)
            names.append(prop)
        except Exception:  # noqa: BLE001
            pass
    DATA["material_readable_props"] = sorted(names)

wanted = ["MaterialExpressionWorldAlignedTexture", "MaterialExpressionWorldAlignedNormal",
          "MaterialExpressionStaticSwitchParameter", "MaterialExpressionStaticSwitch",
          "MaterialExpressionTime", "MaterialExpressionNoise", "MaterialExpressionTextureObjectParameter",
          "MaterialExpressionTextureObject", "MaterialExpressionVertexInterpolator",
          "MaterialExpressionAppendVector", "MaterialExpressionConstant2Vector",
          "MaterialExpressionVertexColor", "MaterialExpressionWorldPosition", "MaterialExpressionCameraPositionWS",
          "MaterialExpressionCameraVectorWS", "MaterialExpressionDotProduct", "MaterialExpressionPower",
          "MaterialExpressionCustom", "MaterialExpressionTextureCoordinate", "MaterialExpressionSine",
          "MaterialExpressionComponentMask", "MaterialExpressionScalarParameter", "MaterialExpressionVectorParameter",
          "MaterialExpressionMultiply", "MaterialExpressionAdd", "MaterialExpressionLerp",
          "MaterialExpressionTextureSampleParameter2D", "MaterialExpressionNormalize", "MaterialExpressionAbs",
          "MaterialExpressionSaturate", "MaterialExpressionOneMinus", "MaterialExpressionSubtract",
          "MaterialExpressionDivide", "MaterialExpressionConstant", "MaterialExpressionMask",
          "MaterialExpressionDistance", "MaterialExpressionMin", "MaterialExpressionMax"]
DATA["has_expression"] = {n: hasattr(unreal, n) for n in wanted}

mpc = unreal.load_asset("/Game/Environment/Materials/MPC_Wind")
DATA["mpc_exists"] = mpc is not None
if mpc is not None:
    DATA["mpc_api"] = sorted(m for m in dir(mpc) if "parameter" in m.lower())

# material instance creation API
DATA["mi_factory"] = hasattr(unreal, "MaterialInstanceConstantFactoryNew")
DATA["world_aligned_props"] = {}
if hasattr(unreal, "MaterialExpressionWorldAlignedTexture"):
    try:
        node = unreal.new_object(unreal.MaterialExpressionWorldAlignedTexture)
        DATA["world_aligned_props"]["inputs"] = [
            str(x) for x in unreal.MaterialEditingLibrary.get_material_expression_input_names(node)]
    except Exception as exc:  # noqa: BLE001
        DATA["world_aligned_props"]["error"] = repr(exc)

# StaticSwitchParameter properties
if hasattr(unreal, "MaterialExpressionStaticSwitchParameter"):
    try:
        node = unreal.new_object(unreal.MaterialExpressionStaticSwitchParameter)
        DATA["switch_inputs"] = [
            str(x) for x in unreal.MaterialEditingLibrary.get_material_expression_input_names(node)]
        props = []
        for prop in ("parameter_name", "default_value", "value"):
            try:
                props.append([prop, str(node.get_editor_property(prop))])
            except Exception as exc:  # noqa: BLE001
                props.append([prop, "ERR " + repr(exc)])
        DATA["switch_props"] = props
    except Exception as exc:  # noqa: BLE001
        DATA["switch_error"] = repr(exc)

with open(OUT, "w", encoding="utf-8") as handle:
    json.dump(DATA, handle, indent=1, ensure_ascii=False)
unreal.log("E2A_PROBE5 wrote " + OUT)
unreal.SystemLibrary.quit_editor()
