"""Is the Python FExpressionInput.expression accessor usable at all?

Loads an engine material (WorldGridMaterial / DefaultMaterial) and a known-wired project
material, then dumps how many of each node's inputs report a source expression. If the engine
material's wired graph also reports None everywhere, the accessor is the problem and my
"connections are missing" reading was wrong.

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject \
    -ExecutePythonScript=Tools/art/_probe_e2b_connections.py -unattended -nullrhi -nosplash -stdout
"""
import json
import os

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
OUT = PROJECT_DIR + "/build/e2b/connections.json"
MEL = unreal.MaterialEditingLibrary
D = {}


def dump(path):
    mat = unreal.load_asset(path)
    if not isinstance(mat, unreal.Material):
        return {"loaded": False}
    exprs = MEL.get_material_expressions(mat)
    wired = 0
    total = 0
    detail = []
    for expr in exprs:
        try:
            inputs = MEL.get_inputs_for_material_expression(mat, expr)
        except Exception as exc:  # noqa: BLE001
            return {"loaded": True, "error": repr(exc)}
        row = []
        for inp in inputs or []:
            total += 1
            try:
                src = inp.expression
            except Exception as exc:  # noqa: BLE001
                src = "ERR:" + repr(exc)
            if src is not None:
                wired += 1
            row.append(src.get_name() if hasattr(src, "get_name") else str(src))
        detail.append([expr.get_name(), str(expr.get_class().get_name()), row])
    prop = {}
    for pname in ("MP_BASE_COLOR", "MP_OPACITY_MASK", "MP_NORMAL", "MP_EMISSIVE_COLOR"):
        target = getattr(unreal.MaterialProperty, pname, None)
        if target is None:
            continue
        try:
            src = MEL.get_material_property_input_node(mat, target)
            prop[pname] = src.get_name() if src is not None else None
        except Exception as exc:  # noqa: BLE001
            prop[pname] = "ERR:" + repr(exc)
    return {"loaded": True, "nodes": len(exprs), "inputs": total, "wired": wired,
            "props": prop, "detail": detail[:12]}


for path in ("/Engine/EngineMaterials/WorldGridMaterial",
             "/Engine/EngineMaterials/DefaultMaterial",
             "/Game/Art/Materials/M_Ground",
             "/Game/Environment/Materials/M_VegCard_Master",
             "/Game/Environment/Materials/M_VegCard_Impostor"):
    D[path] = dump(path)

os.makedirs(os.path.dirname(OUT), exist_ok=True)
with open(OUT, "w", encoding="utf-8") as fh:
    json.dump(D, fh, indent=1, ensure_ascii=False)
print("E2B_CONN " + json.dumps({k: {kk: vv for kk, vv in v.items() if kk != "detail"}
                                for k, v in D.items()}, ensure_ascii=False))
unreal.log("E2B_CONN wrote " + OUT)
unreal.SystemLibrary.quit_editor()
