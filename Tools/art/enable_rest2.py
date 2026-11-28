import bpy, json

mods = ["bl_ext.blender_org.io_scene_psk_psa", "bl_ext.blender_org.quad_size_equalizer", "bl_ext.blender_org.uvgami"]
out = {"attempts": []}
for m in mods:
    try:
        r = bpy.ops.preferences.addon_enable(module=m)
        out["attempts"].append({"module": m, "result": str(r)})
    except Exception as e:
        out["attempts"].append({"module": m, "error": "%s: %s" % (type(e).__name__, e)})

out["enabled_final"] = sorted(bpy.context.preferences.addons.keys())
try:
    bpy.ops.wm.save_userpref()
    out["save"] = "ok"
except Exception as e:
    out["save"] = str(e)
print("DSHENABLE2 " + json.dumps(out, ensure_ascii=False))
