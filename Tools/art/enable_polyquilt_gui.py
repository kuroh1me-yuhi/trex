import bpy, json, os

out = {"mode": "gui", "attempts": []}
# ensure the extension package is present in the repo dir first
repo_dir = None
for r in bpy.context.preferences.extensions.repos:
    if r.module == "blender_org":
        repo_dir = r.directory
        break
out["repo_dir"] = repo_dir
out["repo_listing"] = sorted(os.listdir(repo_dir)) if repo_dir and os.path.isdir(repo_dir) else []

zip_path = r"E:\Tools\blender\ext-zips\PolyQuilt_Fork-1.46.8.zip"
if os.path.isfile(zip_path) and "PolyQuilt_Fork" not in out["repo_listing"]:
    try:
        r = bpy.ops.extensions.package_install_files(filepath=zip_path, repo="blender_org", enable_on_install=True)
        out["install"] = str(r)
    except Exception as e:
        out["install"] = "%s: %s" % (type(e).__name__, e)

try:
    r = bpy.ops.preferences.addon_enable(module="bl_ext.blender_org.PolyQuilt_Fork")
    out["enable"] = str(r)
except Exception as e:
    out["enable"] = "%s: %s" % (type(e).__name__, e)

out["enabled_final"] = sorted(bpy.context.preferences.addons.keys())
try:
    bpy.ops.wm.save_userpref()
    out["save"] = "ok"
except Exception as e:
    out["save"] = str(e)

print("DSHPOLYQUILT " + json.dumps(out, ensure_ascii=False))
bpy.ops.wm.quit_blender()
