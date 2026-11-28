import bpy, json
from collections import Counter
c = Counter(); names = []
for op in dir(bpy.types):
    cls = getattr(bpy.types, op)
    mod = getattr(cls, "__module__", "") or ""
    if mod.startswith("bl_ext."):
        key = mod.split("bl_ext.blender_org.")[-1]
        c[key] += 1
        names.append((key, op))
print("DSHCOVER " + json.dumps({"per_module": dict(c), "mesh2rig": [n for k,n in names if k.lower().startswith("mesh2rig")], "b2ue": [n for k,n in names if "rig_exporter" in k.lower()], "slp": [n for k,n in names if "separate_loose" in k.lower()]}, ensure_ascii=False))
