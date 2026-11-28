"""E2a probe 9: exact pin names for Sine/Power + material shadow flag names."""
import json
import unreal
OUT = unreal.Paths.project_dir().replace("\\", "/").rstrip("/") + "/build/e2a/probe9.json"
D = {}
MEL = unreal.MaterialEditingLibrary
root = "/Game/Environment/_probe"
if not unreal.EditorAssetLibrary.does_directory_exist(root):
    unreal.EditorAssetLibrary.make_directory(root)
mat = unreal.load_asset(root + "/M_ProbePins")
if mat is None:
    mat = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        "M_ProbePins", root, unreal.Material, unreal.MaterialFactoryNew())
for name in ("MaterialExpressionSine", "MaterialExpressionPower", "MaterialExpressionAppendVector",
             "MaterialExpressionLinearInterpolate", "MaterialExpressionDistance",
             "MaterialExpressionDivide", "MaterialExpressionAdd", "MaterialExpressionMultiply"):
    node = MEL.create_material_expression(mat, getattr(unreal, name), 0, 0)
    D[name] = [str(x) for x in MEL.get_material_expression_input_names(node)]
D["material_props"] = sorted(m for m in dir(unreal.Material) if not m.startswith("_"))
unreal.EditorAssetLibrary.delete_asset(root + "/M_ProbePins")
unreal.EditorAssetLibrary.delete_directory(root)
with open(OUT, "w", encoding="utf-8") as fh:
    json.dump(D, fh, indent=1, ensure_ascii=False)
unreal.log("E2A_PROBE9 wrote " + OUT)
unreal.SystemLibrary.quit_editor()
