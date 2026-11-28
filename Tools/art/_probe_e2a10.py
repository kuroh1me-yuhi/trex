"""E2a probe 10: does MPC_Wind actually carry its parameters, and do the materials bind it?"""
import json
import unreal
OUT = unreal.Paths.project_dir().replace("\\", "/").rstrip("/") + "/build/e2a/probe10.json"
D = {}
mpc = unreal.load_asset("/Game/Environment/Materials/MPC_Wind")
D["mpc_loaded"] = mpc is not None
if mpc is not None:
    scalars = mpc.get_editor_property("scalar_parameters") or []
    vectors = mpc.get_editor_property("vector_parameters") or []
    D["scalars"] = [[str(s.get_editor_property("parameter_name")),
                     float(s.get_editor_property("default_value"))] for s in scalars]
    D["vectors"] = [[str(v.get_editor_property("parameter_name")),
                     str(v.get_editor_property("default_value"))] for v in vectors]
for name in ("M_VegCard_Master", "M_VegCard_Impostor"):
    mat = unreal.load_asset("/Game/Environment/Materials/" + name)
    if not isinstance(mat, unreal.Material):
        D[name] = "missing"
        continue
    collections = []
    for expr in unreal.MaterialEditingLibrary.get_material_expressions(mat):
        if expr.get_class().get_name() == "MaterialExpressionCollectionParameter":
            coll = expr.get_editor_property("collection")
            collections.append([str(expr.get_editor_property("parameter_name")),
                                coll.get_path_name() if coll else None])
    D[name] = {"collection_params": collections}
with open(OUT, "w", encoding="utf-8") as fh:
    json.dump(D, fh, indent=1, ensure_ascii=False)
unreal.log("E2A_PROBE10 wrote " + OUT)
unreal.SystemLibrary.quit_editor()
