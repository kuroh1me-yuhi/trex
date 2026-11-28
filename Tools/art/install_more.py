import bpy, os, json

ZIPDIR = r"E:\Tools\blender\ext-zips"
NEW = ["magic_uv", "EdgeFlow", "looptools", "mesh_repair_tools", "smart_mesh_cleaner_pro", "skinify_rig", "auto_mirror", "bake_preflight"]

repo_dir = None
for r in bpy.context.preferences.extensions.repos:
    if r.module == "blender_org":
        repo_dir = r.directory
        break
existing = set(os.listdir(repo_dir)) if repo_dir and os.path.isdir(repo_dir) else set()

out = {"repo_dir": repo_dir, "already": sorted(existing), "installed": [], "failed": []}
zips = [f for f in sorted(os.listdir(ZIPDIR)) if any(f.startswith(n + "-") for n in NEW)]
for fn in zips:
    try:
        r = bpy.ops.extensions.package_install_files(filepath=os.path.join(ZIPDIR, fn), repo="blender_org", enable_on_install=True)
        out["installed"].append({"zip": fn, "r": str(r)})
    except Exception as e:
        out["failed"].append({"zip": fn, "err": "%s: %s" % (type(e).__name__, e)})

out["enabled_final"] = sorted(bpy.context.preferences.addons.keys())
try:
    bpy.ops.wm.save_userpref()
    out["save"] = "ok"
except Exception as e:
    out["save"] = str(e)
print("DSHINSTALL2 " + json.dumps(out, ensure_ascii=False))
