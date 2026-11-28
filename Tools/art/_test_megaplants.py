"""Load-test the Megaplant library installed into /Game/Megaplant_Library."""
import json

import unreal

out = {"ok": [], "fail": []}
paths = [
    "/Game/Megaplant_Library/Tree_English_Oak/Tree_English_Oak_Forest_01/Tree_English_Oak_Forest_01_A",
    "/Game/Megaplant_Library/Tree_English_Oak/Materials/MI_English_Oak_Foliage_01",
    "/Game/Megaplant_Library/Tree_Silver_Birch/Tree_Silver_Birch_Forest_01/Tree_Silver_Birch_Forest_01_A",
    "/Game/Megaplant_Library/Plant_Bracken_Fern/Plant_Bracken_Fern_01/SKM_Branch_Bracken_Fern_01",
]
for p in paths:
    a = unreal.load_asset(p)
    if a is None:
        out["fail"].append(p)
        continue
    entry = {"path": p, "class": a.get_class().get_name()}
    try:
        entry["bounds"] = [round(v, 1) for v in a.get_bounding_box().get_editor_property("box_extent").to_tuple()]
    except Exception:  # noqa: BLE001
        pass
    out["ok"].append(entry)
print("MEGA " + json.dumps(out))
