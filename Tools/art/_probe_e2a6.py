"""E2a probe 6: material function paths + MaterialInstanceConstant setter API."""
import json

import unreal

OUT = unreal.Paths.project_dir().replace("\\", "/").rstrip("/") + "/build/e2a/probe6.json"
DATA = {}
MEL = unreal.MaterialEditingLibrary

CANDIDATES = [
    "/Engine/Functions/Engine_MaterialFunctions02/WorldAlignedTexture.WorldAlignedTexture",
    "/Engine/Functions/Engine_MaterialFunctions02/WorldAlignedNormal.WorldAlignedNormal",
    "/Engine/Functions/Engine_MaterialFunctions03/WorldAlignedNormal.WorldAlignedNormal",
    "/Engine/Functions/Engine_MaterialFunctions02/Utility/WorldAlignedNormal.WorldAlignedNormal",
    "/Engine/Functions/Engine_MaterialFunctions02/WorldAlignedNormal",
    "/Engine/Functions/Engine_MaterialFunctions02/WorldAlignedTexture",
]
DATA["functions"] = {}
for path in CANDIDATES:
    asset = unreal.load_asset(path)
    DATA["functions"][path] = bool(asset is not None)

DATA["has_lerp"] = hasattr(unreal, "MaterialExpressionLinearInterpolate")
DATA["has_mfcall"] = hasattr(unreal, "MaterialExpressionMaterialFunctionCall")
DATA["mfc_inputs"] = None
if DATA["has_mfcall"]:
    try:
        node = unreal.new_object(unreal.MaterialExpressionMaterialFunctionCall)
        DATA["mfc_inputs"] = [str(x) for x in MEL.get_material_expression_input_names(node)]
    except Exception as exc:  # noqa: BLE001
        DATA["mfc_inputs"] = "ERR " + repr(exc)

# find any world-aligned function assets the engine ships
DATA["engine_function_search"] = []
for root in ("/Engine/Functions",):
    for path in unreal.EditorAssetLibrary.list_assets(root, recursive=True, include_folder=False) or []:
        lower = path.lower()
        if "worldaligned" in lower:
            DATA["engine_function_search"].append(path)

# MI setter API
DATA["mi_api"] = sorted(m for m in dir(unreal.MaterialInstanceConstant)
                        if m.startswith("set_") or m.startswith("get_"))[:60]
DATA["mi_override_class"] = hasattr(unreal, "MaterialInstanceBasePropertyOverrides")

with open(OUT, "w", encoding="utf-8") as handle:
    json.dump(DATA, handle, indent=1, ensure_ascii=False)
unreal.log("E2A_PROBE6 wrote " + OUT)
unreal.SystemLibrary.quit_editor()
