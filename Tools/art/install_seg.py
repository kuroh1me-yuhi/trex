import bpy, os, json

ZIPDIR = r"E:\Tools\blender\ext-zips"
NEW = ["separate_by_collision", "smart_selection_propagation", "Cross_Select",
       "sphere_select", "fill_select_between", "Mask_To_Vertex_Color_Pro",
       "LostSelection", "weight_bucket"]

out = {"installed": [], "failed": []}
zips = [f for f in sorted(os.listdir(ZIPDIR)) if any(f.startswith(n + "-") for n in NEW)]
for fn in zips:
    try:
        r = bpy.ops.extensions.package_install_files(filepath=os.path.join(ZIPDIR, fn),
                                                     repo="blender_org", enable_on_install=True)
        out["installed"].append({"zip": fn, "r": str(r)})
    except Exception as e:
        out["failed"].append({"zip": fn, "err": "%s: %s" % (type(e).__name__, e)})

# deliberately keep PolyQuilt's GUI-only path intact; enable what loaded
mods = ["bl_ext.blender_org." + n for n in NEW]
for m in mods:
    if m in bpy.context.preferences.addons:
        continue
    try:
        bpy.ops.preferences.addon_enable(module=m)
    except Exception as e:
        out["failed"].append({"enable": m, "err": "%s: %s" % (type(e).__name__, e)})

out["enabled_final"] = sorted(bpy.context.preferences.addons.keys())
try:
    bpy.ops.wm.save_userpref()
    out["save"] = "ok"
except Exception as e:
    out["save"] = str(e)
print("DSHINSTALL3 " + json.dumps(out, ensure_ascii=False))
