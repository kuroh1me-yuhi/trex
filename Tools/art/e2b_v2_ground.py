"""E2b v2 - B (ground): put the E2a terrain master (macro variation + detail normal) in charge
of the shipped terrain, and turn the macro noise into visible dirt / dry patches.

`MI_GroundTerrain` (the instance the terrain mesh actually uses) inherits from `M_Ground`.
`M_GroundTerrain` is the E2a duplicate of `M_Ground` with macro variation, view tiling and a
detail normal appended, and its extra parameters are already exposed - so switching the parent
gives the ground soil/dry patchiness without touching M_Ground (which lives under Content/Art).
`--revert` puts the original parent back, which is the escape hatch if the duplicate ever fails
to compile.

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject \
    -ExecutePythonScript=Tools/art/e2b_v2_ground.py -unattended -nullrhi -nosplash -stdout
  (add --revert as the last argument to roll back)
"""
import json
import os
import sys

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
OUT = PROJECT_DIR + "/build/e2b/v2_ground.json"
MEL = unreal.MaterialEditingLibrary
REVERT = "--revert" in sys.argv
D = {"ok": False, "revert": REVERT, "errors": []}

INST_PATH = "/Game/Environment/Materials/Instances/MI_GroundTerrain_E2a"
MASTER = "/Game/Environment/Materials/M_GroundTerrain"
ORIGINAL = "/Game/Art/Materials/M_Ground"

# dirt / dry patch knobs: two octaves, the small one is cm-scale so it reads as soil showing
# through the grass rather than as a big blurry gradient.
TUNE = {
    # v3: the v2 set (0.75 / 26 m / 7 m / view tiling 0.35 / detail normal 0.35) painted diagonal
    # streaks over every slope - the added terms are world-projected, so on a slope they stretch
    # along the fall line. Big low-frequency tiles, no view tiling, no detail normal: only a
    # large-scale colour patch.
    "EnableMacroVariation": 1.0,
    "MacroVariationStrength": 0.22,
    "MacroTileCm": 8000.0,
    "MacroTileCm2": 6000.0,
    "EnableViewTiling": 0.0,
    "ViewTilingStrength": 0.0,
    "EnableDetailNormal": 0.0,
    "DetailNormalStrength": 0.0,
}

mi = unreal.load_asset(INST_PATH)
if not isinstance(mi, unreal.MaterialInstanceConstant):
    D["errors"].append("MI_GroundTerrain missing")
else:
    parent = unreal.load_asset(MASTER if not REVERT else ORIGINAL)
    if not isinstance(parent, unreal.Material):
        D["errors"].append("parent missing: " + (MASTER if not REVERT else ORIGINAL))
    else:
        MEL.set_material_instance_parent(mi, parent)
        if not REVERT:
            for name, value in TUNE.items():
                try:
                    MEL.set_material_instance_scalar_parameter_value(mi, name, float(value))
                except Exception as exc:  # noqa: BLE001
                    D["errors"].append("param %s: %r" % (name, exc))
        unreal.EditorAssetLibrary.save_loaded_asset(mi)
        reloaded = unreal.load_asset(INST_PATH)
        D["instance"] = {
            "parent": reloaded.get_editor_property("parent").get_path_name(),
            "scalars": {},
        }
        for name in TUNE:
            try:
                D["instance"]["scalars"][name] = round(
                    float(reloaded.get_editor_property("parameter_value")), 4)
            except Exception:  # noqa: BLE001
                pass
        # read the values back through the material instance API (the editor property route
        # above only works for the parent material)
        for name in TUNE:
            try:
                D["instance"]["scalars"][name] = round(
                    float(MEL.get_material_instance_scalar_parameter_value(reloaded, name)), 4)
            except Exception:  # noqa: BLE001
                pass
        D["instance"]["nodes_parent"] = len(MEL.get_material_expressions(parent))

D["ok"] = not D["errors"]
with open(OUT, "w", encoding="utf-8") as fh:
    json.dump(D, fh, indent=1, ensure_ascii=False)
unreal.log("E2B_V2_GROUND " + json.dumps(D, ensure_ascii=False))
unreal.SystemLibrary.quit_editor()
