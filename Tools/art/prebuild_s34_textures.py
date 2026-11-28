"""world - S34: pre-build the 8K/4K HD textures one at a time into DDC.

The game session crashed with an access violation while ~30 8K textures were built
concurrently at level load (each build reserves ~4.5 GB transient memory). Building
them serially here warms the DDC so the game only loads cached platform data.

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -run=pythonscript \
      -script=E:/gameset/Tools/art/prebuild_s34_textures.py -unattended -nullrhi -nosplash -stdout
"""

import json
import os
import time
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
TEX_DIR = "/Game/Realistic/Materials/HD/Textures"
OUT = PROJECT_DIR + "/build/s34/prebuild.json"
D = {"built": [], "errors": [], "seconds": 0.0}


def log(m):
    print("S34PRE " + str(m))


def main():
    t0 = time.time()
    assets = sorted(unreal.EditorAssetLibrary.list_assets(TEX_DIR, recursive=False, include_folder=False))
    log("assets=%d" % len(assets))
    for i, path in enumerate(assets):
        name = path.split("/")[-1].split(".")[0]
        t = time.time()
        try:
            tex = unreal.load_asset(path)
            if tex is None:
                D["errors"].append("missing " + path)
                continue
            try:
                tex.update_resource()
            except Exception as exc:  # noqa: BLE001
                D["errors"].append("%s update_resource: %r" % (name, exc))
            unreal.EditorAssetLibrary.save_loaded_asset(tex)
            try:
                unreal.SystemLibrary.collect_garbage()
            except Exception:  # noqa: BLE001
                pass
            D["built"].append({"name": name, "seconds": round(time.time() - t, 2),
                               "size": [int(tex.blueprint_get_size_x()), int(tex.blueprint_get_size_y())],
                               "maxTex": int(tex.get_editor_property("max_texture_size")),
                               "vt": bool(tex.get_editor_property("virtual_texture_streaming"))})
        except Exception as exc:  # noqa: BLE001
            D["errors"].append("%s: %r" % (name, exc))
            log("ERROR %s: %r" % (name, exc))
        if i % 8 == 0:
            log("%d/%d %s" % (i + 1, len(assets), name))
    D["seconds"] = round(time.time() - t0, 1)
    log("S34PRE_DONE built=%d errors=%d %.1fs" % (len(D["built"]), len(D["errors"]), D["seconds"]))


try:
    main()
except Exception:
    D["errors"].append(traceback.format_exc())
    log("FATAL " + traceback.format_exc())
finally:
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8") as fh:
        json.dump(D, fh, indent=2, ensure_ascii=False)
    try:
        unreal.SystemLibrary.quit_editor()
    except Exception:
        pass
