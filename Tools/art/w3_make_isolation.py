"""W3 probe 4: per-layer albedo isolation MIs (one layer's albedo -> WhiteSquareTexture).

Each MI differs from MI_GroundTerrain_S50 in exactly ONE layer's albedo, so a band that
disappears (goes white) in one of the shots names the layer that draws it.
"""
import json
import os

import unreal

PROJECT = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
OUT = PROJECT + "/build/w3/assets4.json"
INST = "/Game/Environment/Materials/Instances"
EAL = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
WHITE = "/Engine/EngineResources/WhiteSquareTexture"

PLANS = {
    "MI_W3_WhiteMeadow": ["T_meadow_D"],
    "MI_W3_WhiteWeeds": ["T_weeds_D"],
    "MI_W3_WhiteDry": ["T_dry_D"],
    "MI_W3_WhiteForest": ["T_forest_D"],
    "MI_W3_WhiteWet": ["T_wet_D"],
    "MI_W3_WhiteSlope": ["T_slope_D"],
    "MI_W3_WhiteSand": ["T_sand_D"],
    "MI_W3_WhiteRock": ["T_rock_D"],
    "MI_W3_WhiteAllButSlope": ["T_meadow_D", "T_weeds_D", "T_dry_D", "T_forest_D", "T_wet_D",
                               "T_sand_D", "T_rock_D"],
}
REPORT = {"created": [], "skipped": [], "errors": []}


def log(m):
    print("W3P4 " + str(m))
    unreal.log("W3P4 " + str(m))


def main():
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    tex = unreal.load_asset(WHITE)
    if tex is None:
        REPORT["errors"].append("no white texture")
    for name, params in PLANS.items():
        path = INST + "/" + name
        if EAL.does_asset_exist(path):
            REPORT["skipped"].append(path)
            continue
        mi = EAL.duplicate_asset(INST + "/MI_GroundTerrain_S50", path)
        if mi is None:
            REPORT["errors"].append("duplicate failed " + name)
            continue
        for p in params:
            try:
                MEL.set_material_instance_texture_parameter_value(mi, p, tex)
            except Exception as exc:  # noqa: BLE001
                REPORT["errors"].append("%s %s: %r" % (name, p, exc))
        EAL.save_loaded_asset(mi)
        REPORT["created"].append(path)
        log("created " + name + " white=" + ",".join(params))
    with open(OUT, "w", encoding="utf-8") as fh:
        json.dump(REPORT, fh, indent=1, ensure_ascii=False)
    log("wrote " + OUT)


main()
