"""E2a probe 8: Custom-node input API + arithmetic expression availability."""
import json
import unreal

OUT = unreal.Paths.project_dir().replace("\\", "/").rstrip("/") + "/build/e2a/probe8.json"
DATA = {}
MEL = unreal.MaterialEditingLibrary
for name in ("MaterialExpressionCustom", "MaterialExpressionFloor", "MaterialExpressionFmod",
             "MaterialExpressionFrac", "MaterialExpressionArctangent2", "MaterialExpressionLinearInterpolate",
             "MaterialExpressionClamp", "MaterialExpressionAppendVector", "MaterialExpressionTextureObjectParameter",
             "MaterialExpressionSine", "MaterialExpressionCosine", "MaterialExpressionIf",
             "MaterialExpressionFresnel", "MaterialExpressionVertexNormalWS", "MaterialExpressionPixelNormalWS",
             "MaterialExpressionObjectPositionWS", "MaterialExpressionCameraPositionWS"):
    DATA[name] = hasattr(unreal, name)

root = "/Game/Environment/_probe"
if not unreal.EditorAssetLibrary.does_directory_exist(root):
    unreal.EditorAssetLibrary.make_directory(root)
mat = unreal.load_asset(root + "/M_ProbeCustom")
if mat is None:
    mat = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        "M_ProbeCustom", root, unreal.Material, unreal.MaterialFactoryNew())
node = MEL.create_material_expression(mat, unreal.MaterialExpressionCustom, 0, 0)
props = {}
for prop in ("code", "output_type", "description", "inputs", "additional_defines", "additional_outputs",
             "show_code", "include_file_paths", "custom_inputs"):
    try:
        node.set_editor_property(prop, node.get_editor_property(prop))
        props[prop] = "readable"
    except Exception as exc:  # noqa: BLE001
        props[prop] = "ERR " + repr(exc)[:120]
DATA["custom_props"] = props
DATA["custom_output_types"] = sorted(m for m in dir(unreal.CustomMaterialOutputType) if not m.startswith("_"))
DATA["has_custom_input_struct"] = hasattr(unreal, "CustomInput")
if hasattr(unreal, "CustomInput"):
    DATA["custom_input_fields"] = sorted(m for m in dir(unreal.CustomInput) if not m.startswith("_"))
# try to add an input
try:
    inp = unreal.CustomInput()
    inp.set_editor_property("input_name", "UV")
    node.set_editor_property("inputs", [inp])
    DATA["custom_input_set"] = True
    DATA["pins_after"] = [str(x) for x in MEL.get_material_expression_input_names(node)]
except Exception as exc:  # noqa: BLE001
    DATA["custom_input_set"] = "ERR " + repr(exc)[:300]
unreal.EditorAssetLibrary.delete_asset(root + "/M_ProbeCustom")
unreal.EditorAssetLibrary.delete_directory(root)
with open(OUT, "w", encoding="utf-8") as fh:
    json.dump(DATA, fh, indent=1, ensure_ascii=False)
unreal.log("E2A_PROBE8 wrote " + OUT)
unreal.SystemLibrary.quit_editor()
