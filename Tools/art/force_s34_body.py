"""world - S34: force the body material slots (2/6) via a rebuilt StaticMaterial array."""
import json
import os
import sys
import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
HD_MAT = "/Game/Realistic/Materials/HD"
D = {"set": [], "errors": []}
ASSIGN = {
    "SM_Assembler": "MI_HD_Concrete_4K",
    "SM_Miner": "MI_HD_Plastic_4K",
    "SM_Furnace": "MI_HD_Ceramic_4K",
    "SM_Generator": "MI_HD_Concrete_4K",
    "SM_Crusher": "MI_HD_Plastic_4K",
}
for name, mi_name in ASSIGN.items():
    path = "/Game/Art/Machines/%s.%s" % (name, name)
    mesh = unreal.load_asset(path)
    mi = unreal.load_asset(HD_MAT + "/" + mi_name)
    if mesh is None or mi is None:
        D["errors"].append("missing %s / %s" % (name, mi_name))
        continue
    old = list(mesh.get_editor_property("static_materials"))
    arr = unreal.Array(unreal.StaticMaterial)
    for i, s in enumerate(old):
        ns = unreal.StaticMaterial()
        slot_name = s.get_editor_property("material_slot_name")
        cur = s.get_editor_property("material_interface")
        ns.set_editor_property("material_slot_name", slot_name)
        ns.set_editor_property("material_interface", mi if i in (2, 6) else cur)
        arr.append(ns)
    try:
        mesh.modify()
        mesh.set_editor_property("static_materials", arr)
        unreal.EditorAssetLibrary.save_asset(path, only_if_is_dirty=False)
        D["set"].append(name)
    except Exception as exc:  # noqa: BLE001
        D["errors"].append("%s: %r" % (name, exc))
print("S34BODY " + json.dumps(D))
with open(PROJECT_DIR + "/build/s34/force_body.json", "w", encoding="utf-8") as fh:
    json.dump(D, fh, indent=2)
try:
    unreal.SystemLibrary.quit_editor()
except Exception:
    pass
