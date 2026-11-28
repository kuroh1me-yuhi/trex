"""world - S34: fix HD material sampler types (ORM must use the Masks sampler).

TC_MASKS textures require MaterialSamplerType.MASKS, otherwise PCD3D_SM5 compile fails
with "Sampler type is Linear Color, should be Masks" and UE falls back to Default Material.

Also optionally caps the HD texture max size (S34_MAX_TEX=4096) to keep 8K sources
from building an 8K resource on GPUs that cannot hold them.

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -run=pythonscript \
      -script=E:/gameset/Tools/art/fix_s34_materials.py -unattended -nullrhi -nosplash -stdout
"""

import os
import sys
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
MATS = ["/Game/Realistic/Materials/HD/M_HD_Surface", "/Game/Art/Materials/M_Ground"]
TEX_DIR = "/Game/Realistic/Materials/HD/Textures"
D = {"fixed": [], "errors": [], "capped": []}
MAXTEX = int(os.environ.get("S34_MAX_TEX", "0") or 0)


def log(m):
    print("S34FIX " + str(m))


def main():
    mel = unreal.MaterialEditingLibrary
    for path in MATS:
        mat = unreal.load_asset(path)
        if mat is None:
            D["errors"].append("missing " + path)
            continue
        changed = 0
        for expr in mel.get_material_expressions(mat):
            if expr.get_class().get_name() != "MaterialExpressionTextureSampleParameter2D":
                continue
            try:
                name = str(expr.get_editor_property("parameter_name"))
            except Exception:  # noqa: BLE001
                continue
            if name.endswith("_ORM"):
                expr.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
                changed += 1
        mel.recompile_material(mat)
        unreal.EditorAssetLibrary.save_loaded_asset(mat)
        D["fixed"].append({"material": path, "orm_samplers": changed})
        log("%s orm_samplers=%d" % (path, changed))

    if MAXTEX:
        for asset in unreal.EditorAssetLibrary.list_assets(TEX_DIR, recursive=False, include_folder=False):
            tex = unreal.load_asset(asset)
            if tex is None:
                continue
            try:
                tex.set_editor_property("max_texture_size", MAXTEX)
                unreal.EditorAssetLibrary.save_loaded_asset(tex)
                D["capped"].append(asset)
            except Exception as exc:  # noqa: BLE001
                D["errors"].append("%s: %r" % (asset, exc))
        log("capped %d textures to %d" % (len(D["capped"]), MAXTEX))


try:
    main()
except Exception:
    D["errors"].append(traceback.format_exc())
    log("FATAL " + traceback.format_exc())
finally:
    import json
    with open(PROJECT_DIR + "/build/s34/fix_materials.json", "w", encoding="utf-8") as fh:
        json.dump(D, fh, indent=2, ensure_ascii=False)
    try:
        unreal.SystemLibrary.quit_editor()
    except Exception:
        pass
