import bpy, json
pats = ["QUILT","POLY","MESH2RIG","RIG2","SEPARATE_LOOSE","SLP_","B2UE","UE_","RIGUE","HRS_"]
found = {}
for op in dir(bpy.types):
    cls = getattr(bpy.types, op)
    mod = getattr(cls, "__module__", "") or ""
    if not mod.startswith("bl_ext."): continue
    for p in pats:
        if p in op:
            found.setdefault(p, []).append(op)
print("DSHTYPES " + json.dumps({k: sorted(v)[:12] for k,v in found.items()}, ensure_ascii=False))
