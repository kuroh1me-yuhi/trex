"""E2a probe 7: MaterialEditingLibrary MI setters + WorldAlignedTexture function-call inputs."""
import json

import unreal

OUT = unreal.Paths.project_dir().replace("\\", "/").rstrip("/") + "/build/e2a/probe7.json"
DATA = {}
MEL = unreal.MaterialEditingLibrary

DATA["mel_setters"] = sorted(m for m in dir(MEL) if "instance" in m.lower())

func = unreal.load_asset("/Engine/Functions/Engine_MaterialFunctions01/Texturing/WorldAlignedTexture.WorldAlignedTexture")
DATA["wal_loaded"] = bool(func is not None)
# which material function inputs does it expose? material_function_inputs is a struct array
try:
    inputs = func.get_editor_property("input_outputs") or []
    DATA["wal_io"] = [{"name": str(s.get_editor_property("input_name") if hasattr(s, "get_editor_property") else s)}
                      for s in inputs]
except Exception as exc:  # noqa: BLE001
    DATA["wal_io"] = "ERR " + repr(exc)
try:
    DATA["wal_desc"] = str(func.get_editor_property("description"))
except Exception:  # noqa: BLE001
    pass

# create a scratch material and attach the function call to learn the pin names
root = "/Game/Environment/_probe"
if not unreal.EditorAssetLibrary.does_directory_exist(root):
    unreal.EditorAssetLibrary.make_directory(root)
mat = unreal.load_asset(root + "/M_ProbeFns")
if mat is None:
    mat = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        "M_ProbeFns", root, unreal.Material, unreal.MaterialFactoryNew())
call = MEL.create_material_expression(mat, unreal.MaterialExpressionMaterialFunctionCall, 0, 0)
call.set_editor_property("material_function", func)
DATA["wal_pins"] = [str(x) for x in MEL.get_material_expression_input_names(call)]
DATA["wal_outputs"] = [str(x) for x in MEL.get_material_expression_output_names(call)]

nrm = unreal.load_asset("/Engine/Functions/Engine_MaterialFunctions01/Texturing/WorldAlignedNormal.WorldAlignedNormal")
DATA["wan_loaded"] = bool(nrm is not None)
call2 = MEL.create_material_expression(mat, unreal.MaterialExpressionMaterialFunctionCall, 300, 0)
call2.set_editor_property("material_function", nrm)
DATA["wan_pins"] = [str(x) for x in MEL.get_material_expression_input_names(call2)]

unreal.EditorAssetLibrary.delete_asset(root + "/M_ProbeFns")
unreal.EditorAssetLibrary.delete_directory(root)

with open(OUT, "w", encoding="utf-8") as handle:
    json.dump(DATA, handle, indent=1, ensure_ascii=False)
unreal.log("E2A_PROBE7 wrote " + OUT)
unreal.SystemLibrary.quit_editor()
