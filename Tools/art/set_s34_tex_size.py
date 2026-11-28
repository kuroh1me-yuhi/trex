"""world - S34: set the built texture size for the 8K source assets / 4K runtime assets.

The 8K assets keep their 8192 source; this only controls the platform resource that
gets built (and therefore the VRAM). Used to compare 8K vs 4K and to pick the runtime.

Env:
  S34_MAX_8K   built size for T_HD_* (no _4K suffix)   default 8192
  S34_MAX_4K   built size for T_HD_*_4K                default 4096

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -run=pythonscript \
      -script=E:/gameset/Tools/art/set_s34_tex_size.py -unattended -nullrhi -nosplash -stdout
"""

import json
import os

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
TEX_DIR = "/Game/Realistic/Materials/HD/Textures"
OUT = PROJECT_DIR + "/build/s34/tex_size.json"
MAX8 = int(os.environ.get("S34_MAX_8K", "8192"))
MAX4 = int(os.environ.get("S34_MAX_4K", "4096"))
D = {"max8": MAX8, "max4": MAX4, "changed": 0, "errors": []}


def log(m):
    print("S34TEX " + str(m))


def main():
    assets = sorted(unreal.EditorAssetLibrary.list_assets(TEX_DIR, recursive=False, include_folder=False))
    for path in assets:
        name = path.split("/")[-1].split(".")[0]
        tex = unreal.load_asset(path)
        if tex is None:
            D["errors"].append("missing " + path)
            continue
        target = MAX4 if name.endswith("_4K") else MAX8
        try:
            if int(tex.get_editor_property("max_texture_size")) != target:
                D["changed"] += 1
            tex.set_editor_property("max_texture_size", target)
            unreal.EditorAssetLibrary.save_loaded_asset(tex)
        except Exception as exc:  # noqa: BLE001
            D["errors"].append("%s: %r" % (name, exc))
    log("S34TEX max8=%d max4=%d assets=%d changed=%d errors=%d"
        % (MAX8, MAX4, len(assets), D["changed"], len(D["errors"])))


try:
    main()
except Exception as exc:  # noqa: BLE001
    D["errors"].append(repr(exc))
finally:
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8") as fh:
        json.dump(D, fh, indent=2, ensure_ascii=False)
    try:
        unreal.SystemLibrary.quit_editor()
    except Exception:
        pass
