import bpy, json

out = {"loaded_from_userpref": True}
out["enabled"] = sorted(bpy.context.preferences.addons.keys())
addons = bpy.context.preferences.addons
out["addon_count"] = len(addons)
out["extensions"] = [k for k in addons.keys() if k.startswith("bl_ext.")]
out["legacy"] = [k for k in addons.keys() if not k.startswith("bl_ext.")]

checks = {}
for name, mod in [
    ("Mesh2Rig", "bl_ext.blender_org.Mesh2Rig"),
    ("easyweight", "bl_ext.blender_org.easyweight"),
    ("humanoid_remap_studio", "bl_ext.blender_org.humanoid_remap_studio"),
    ("blender2ue_rig_exporter", "bl_ext.blender_org.blender2ue_rig_exporter"),
    ("separate_loose_plus", "bl_ext.blender_org.separate_loose_plus"),
    ("image_packer", "bl_ext.blender_org.image_packer"),
    ("ambientcg_material_importer", "bl_ext.blender_org.ambientcg_material_importer"),
    ("lod_gen", "bl_ext.blender_org.lod_gen"),
    ("rigify", "rigify"),
]:
    checks[name] = "enabled" if mod in addons else "NOT_ENABLED"
out["checks"] = checks

# count operator/menu registrations contributed by extensions
ops = [o for o in dir(bpy.ops) if o not in ("__class__",)]
out["has_ext_ops"] = {ns: (ns in ops) for ns in ["mesh2rig", "easyweight", "lod_gen", "image_packer", "ambientcg"]}
print("DSHVERIFY " + json.dumps(out, ensure_ascii=False))
