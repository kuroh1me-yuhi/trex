import bpy, json

out = {"before": sorted(bpy.context.preferences.addons.keys()), "attempts": []}
mods = [
    "bl_ext.blender_org.Mesh2Rig",
    "bl_ext.blender_org.ambientcg_material_importer",
    "bl_ext.blender_org.blender2ue_rig_exporter",
    "bl_ext.blender_org.easyweight",
    "bl_ext.blender_org.humanoid_remap_studio",
    "bl_ext.blender_org.image_packer",
    "bl_ext.blender_org.lod_gen",
    "bl_ext.blender_org.separate_loose_plus",
]
for m in mods:
    try:
        r = bpy.ops.preferences.addon_enable(module=m)
        out["attempts"].append({"m": m, "r": str(r)})
    except Exception as e:
        out["attempts"].append({"m": m, "err": "%s: %s" % (type(e).__name__, e)})
try:
    r = bpy.ops.preferences.addon_enable(module="rigify")
    out["rigify"] = str(r)
except Exception as e:
    out["rigify"] = str(e)

out["after"] = sorted(bpy.context.preferences.addons.keys())
try:
    bpy.ops.wm.save_userpref()
    out["save"] = "ok"
except Exception as e:
    out["save"] = str(e)
print("DSHENABLE3 " + json.dumps(out, ensure_ascii=False))
