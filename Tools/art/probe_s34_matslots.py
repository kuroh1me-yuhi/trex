"""world - S34: print the material interface of every slot for the assigned machine meshes."""
import json
import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
OUT = PROJECT_DIR + "/build/s34/slots.json"
D = {"meshes": {}, "errors": []}
for name in ("SM_Generator", "SM_Miner", "SM_Assembler", "SM_Furnace"):
    mesh = unreal.load_asset("/Game/Art/Machines/%s.%s" % (name, name))
    if mesh is None:
        D["errors"].append("missing " + name)
        continue
    slots = []
    for s in mesh.get_editor_property("static_materials"):
        try:
            mi = s.get_editor_property("material_interface")
            slots.append({"slot": str(s.get_editor_property("material_slot_name")),
                          "material": mi.get_path_name() if mi else ""})
        except Exception as exc:  # noqa: BLE001
            slots.append({"err": repr(exc)})
    D["meshes"][name] = slots
with open(OUT, "w", encoding="utf-8") as fh:
    json.dump(D, fh, indent=2, ensure_ascii=False)
print("S34SLOTS " + json.dumps(D)[:1500])
try:
    unreal.SystemLibrary.quit_editor()
except Exception:
    pass
