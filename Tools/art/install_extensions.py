import bpy, os, sys, json, traceback

ZIPDIR = r"E:\Tools\blender\ext-zips"
REPO = "blender_org"

zips = sorted(f for f in os.listdir(ZIPDIR) if f.lower().endswith(".zip"))
report = {"repo": REPO, "installed": [], "failed": [], "enabled_before": sorted(bpy.context.preferences.addons.keys())}

for fn in zips:
    path = os.path.join(ZIPDIR, fn)
    try:
        r = bpy.ops.extensions.package_install_files(filepath=path, repo=REPO, enable_on_install=True)
        report["installed"].append({"zip": fn, "result": str(r)})
    except Exception as e:
        report["failed"].append({"zip": fn, "error": "%s: %s" % (type(e).__name__, e)})

# enable built-in rigify
try:
    r = bpy.ops.preferences.addon_enable(module="rigify")
    report["rigify"] = str(r)
except Exception as e:
    report["rigify"] = "%s: %s" % (type(e).__name__, e)

report["enabled_after"] = sorted(bpy.context.preferences.addons.keys())

try:
    bpy.ops.wm.save_userpref()
    report["save_userpref"] = "ok"
except Exception as e:
    report["save_userpref"] = "%s: %s" % (type(e).__name__, e)

print("DSHINSTALL " + json.dumps(report, ensure_ascii=False))
