import bpy, os, json

mods = [
    "bl_ext.blender_org.io_scene_psk_psa",
    "bl_ext.blender_org.quad_size_equalizer",
    "bl_ext.blender_org.uvgami",
    "bl_ext.blender_org.PolyQuilt_Fork",
]
out = {"enable_attempts": [], "installed_repo_dir": []}

repo_root = None
for r in bpy.context.preferences.extensions.repos:
    if r.module == "blender_org":
        repo_root = r.directory
        break

if repo_root and os.path.isdir(repo_root):
    out["installed_repo_dir"] = sorted(os.listdir(repo_root))

for m in mods:
    try:
        r = bpy.ops.preferences.addon_enable(module=m)
        out["enable_attempts"].append({"module": m, "result": str(r)})
    except Exception as e:
        out["enable_attempts"].append({"module": m, "error": "%s: %s" % (type(e).__name__, e)})

out["enabled_final"] = sorted(bpy.context.preferences.addons.keys())
try:
    bpy.ops.wm.save_userpref()
    out["save"] = "ok"
except Exception as e:
    out["save"] = str(e)
print("DSHENABLE " + json.dumps(out, ensure_ascii=False))
