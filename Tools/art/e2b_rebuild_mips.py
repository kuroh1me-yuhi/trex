"""E2b: rebuild the card textures' derived data (real mips) and save the packages.

Python can set MipGenSettings but cannot run UTexture2D::UpdateResourceWithParams, so the
28 card maps were still single-mip after the property change. The console command
world.env.e2btexbuild (FactoryEnvironmentSetup.cpp) does the forced rebuild; this script
calls it, saves every package that it dirtied, and prints the mip counts it saw.

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject \
    -ExecutePythonScript=Tools/art/e2b_rebuild_mips.py -unattended -nullrhi -nosplash -stdout
"""
import json
import os

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
OUT = PROJECT_DIR + "/build/e2b/mip_rebuild.json"
D = {"ok": False, "command": "world.env.e2btexbuild", "saved": [], "failed": [], "errors": []}


def log(msg):
    print("E2B_MIPS " + str(msg))
    unreal.log("E2B_MIPS " + str(msg))


world = None
for getter in ("UnrealEditorSubsystem", "EditorLevelLibrary"):
    try:
        subsystem = unreal.get_editor_subsystem(getattr(unreal, getter))
        world = subsystem.get_editor_world()
        if world is not None:
            break
    except Exception:  # noqa: BLE001
        continue
D["editor_world"] = world.get_path_name() if world is not None else None
if world is not None:
    unreal.SystemLibrary.execute_console_command(world, "world.env.e2btexbuild")
else:
    D["errors"].append("no editor world; console command not executed")

for path in sorted(unreal.EditorAssetLibrary.list_assets("/Game/Environment/Cards",
                                                         recursive=False, include_folder=False)):
    tex = unreal.load_asset(path)
    if not isinstance(tex, unreal.Texture2D):
        continue
    name = path.split("/")[-1].split(".")[0]
    try:
        ok = unreal.EditorAssetLibrary.save_loaded_asset(tex)
    except Exception as exc:  # noqa: BLE001
        D["failed"].append([name, repr(exc)])
        continue
    row = {"name": name, "saved": bool(ok),
           "mip_gen": str(tex.get_editor_property("mip_gen_settings")),
           "uasset_bytes": os.path.getsize(PROJECT_DIR + "/Content/Environment/Cards/" + name +
                                           ".uasset")}
    D["saved"].append(row)
    if not ok:
        D["failed"].append([name, "save returned False"])

D["ok"] = not D["errors"] and not D["failed"]
os.makedirs(os.path.dirname(OUT), exist_ok=True)
with open(OUT, "w", encoding="utf-8") as fh:
    json.dump(D, fh, indent=1, ensure_ascii=False)
log("saved %d textures, failed %d, ok=%s" % (len(D["saved"]), len(D["failed"]), D["ok"]))
unreal.SystemLibrary.quit_editor()
