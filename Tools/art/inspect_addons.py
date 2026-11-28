import bpy, addon_utils, os, json, sys

out = {"blender_version": bpy.app.version_string}

# 1) user/target script paths
paths = []
for p in bpy.utils.script_paths():
    paths.append(p)
out["script_paths"] = paths

# 2) addons visible to addon_utils
mods = []
for m in addon_utils.modules():
    name = getattr(m, "__name__", "?")
    info = getattr(m, "bl_info", {}) or {}
    mods.append({
        "module": name,
        "file": getattr(m, "__file__", ""),
        "name": info.get("name", ""),
        "version": info.get("version", ""),
        "category": info.get("category", ""),
    })
out["addon_modules_total"] = len(mods)
out["addon_modules"] = sorted(mods, key=lambda x: x["module"])

# 3) enabled addons from user prefs
enabled = []
try:
    for a in bpy.context.preferences.addons:
        enabled.append(a.module)
except Exception as e:
    enabled.append("ERR " + str(e))
out["enabled_addons"] = enabled

# 4) builtin addons that are useful for this project
interesting = ["rigify", "io_scene_gltf2", "io_scene_fbx", "node_wrangler", "mesh_edit_tools",
               "object_edit_tools", "uv_edit_tools", "curve_edit_tools", "greasepencil",
               "cycles", "extensions"]
out["has_builtin"] = {k: (k in [m["module"] for m in mods]) for k in interesting}

# 5) extension repos (Blender 4.2+)
try:
    prefs = bpy.context.preferences
    repos = []
    for r in prefs.extensions.repos:
        repos.append({"name": r.name, "module": r.module, "url": getattr(r, "remote_url", ""),
                      "enabled": getattr(r, "enabled", None)})
    out["extension_repos"] = repos
except Exception as e:
    out["extension_repos"] = "ERR " + str(e)

# 6) filesystem scan of addons / extensions dirs
scan_dirs = []
appdata = os.environ.get("APPDATA", "")
scan_dirs.append(os.path.join(appdata, "Blender Foundation", "Blender", "4.5", "scripts", "addons"))
scan_dirs.append(os.path.join(appdata, "Blender Foundation", "Blender", "4.5", "extensions"))
scan_dirs.append(r"E:\Tools\blender\4.5\scripts\addons")
scan = {}
for d in scan_dirs:
    try:
        if os.path.isdir(d):
            entries = []
            for n in sorted(os.listdir(d)):
                fp = os.path.join(d, n)
                entries.append({"n": n, "dir": os.path.isdir(fp)})
            scan[d] = entries
        else:
            scan[d] = "MISSING"
    except Exception as e:
        scan[d] = "ERR " + str(e)
out["scan"] = scan

print("DSHADDONS " + json.dumps(out, ensure_ascii=False))
