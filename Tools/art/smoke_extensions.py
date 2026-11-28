import bpy, json

out = {}
# operator namespaces that extensions typically create
ns = [n for n in dir(bpy.ops) if not n.startswith("_")]
out["ns_of_interest"] = {n: (n in ns) for n in
    ["mesh2rig", "easyweight", "lod_gen", "image_packer", "ambientcg",
     "blender2ue_rig_exporter", "humanoid_remap_studio", "separate_loose_plus",
     "poly_quilt", "object_edit_tools", "rigify"]}

# collect operators registered by extension modules
ext_ops = []
for op in dir(bpy.types):
    cls = getattr(bpy.types, op)
    mod = getattr(cls, "__module__", "") or ""
    if mod.startswith("bl_ext."):
        ext_ops.append(op)
out["ext_registered_types"] = len(ext_ops)
out["ext_types_sample"] = sorted(ext_ops)[:40]

# key capability probes
out["has_mesh_data_transfer"] = hasattr(bpy.types, "OBJECT_OT_mesh_data_transfer")
out["rigify_panels"] = [p for p in dir(bpy.types) if p.startswith("RIGIFY_")][:10]
out["addons"] = sorted(bpy.context.preferences.addons.keys())
print("DSHSMOKE " + json.dumps(out, ensure_ascii=False))
