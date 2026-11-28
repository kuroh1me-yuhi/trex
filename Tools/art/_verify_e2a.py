"""E2a final verification: asset inventory + texture settings read-back (evidence for the report)."""
import json
import os

import unreal

OUT = unreal.Paths.project_dir().replace("\\", "/").rstrip("/") + "/build/e2a/verify.json"
D = {"dirs": {}, "hdri": {}, "textures": {}, "materials": {}, "warnings": []}
MEL = unreal.MaterialEditingLibrary


def assets(path):
    if not unreal.EditorAssetLibrary.does_directory_exist(path):
        return []
    return sorted(set(unreal.EditorAssetLibrary.list_assets(path, recursive=True, include_folder=False) or []))


for sub in ("Cards", "Textures", "HDRI", "Vegetation", "Materials"):
    root = "/Game/Environment/" + sub
    listing = assets(root)
    kinds = {}
    for p in listing:
        a = unreal.load_asset(p)
        kinds[a.get_class().get_name() if a else "?"] = kinds.get(a.get_class().get_name() if a else "?", 0) + 1
    D["dirs"][sub] = {"count": len(listing), "classes": kinds}

for name in ("T_HDRI_MorningClear_2K", "T_HDRI_NoonHigh_2K", "T_HDRI_Overcast_2K",
             "T_HDRI_MoonlitNight_2K", "T_HDRI_StarryNight_2K"):
    a = unreal.load_asset("/Game/Environment/HDRI/" + name)
    if a is None:
        D["hdri"][name] = "missing"
        continue
    info = {"class": a.get_class().get_name()}
    for prop in ("max_texture_size", "srgb", "compression_settings", "lod_group", "num_mips"):
        try:
            info[prop] = str(a.get_editor_property(prop))
        except Exception:  # noqa: BLE001
            pass
    D["hdri"][name] = info

for path in ("/Game/Environment/Cards/T_baked_shrub_01_a_D", "/Game/Environment/Cards/T_baked_shrub_01_a_N",
             "/Game/Environment/Cards/T_baked_shrub_01_a_A", "/Game/Environment/Cards/T_impostor_island_tree_01_D",
             "/Game/Environment/Textures/LUT/T_LUT_TealOrange", "/Game/Environment/Textures/Cloud/T_CloudShape_1024",
             "/Game/Environment/Textures/Water/T_water_foam_01_N", "/Game/Environment/Textures/Leaf/T_leaf_single_01_D"):
    a = unreal.load_asset(path)
    if a is None:
        D["textures"][path.rsplit("/", 1)[-1]] = "missing"
        continue
    info = {}
    for prop in ("srgb", "compression_settings", "lod_group", "flip_green_channel", "max_texture_size",
                 "mip_gen_settings", "address_x"):
        try:
            info[prop] = str(a.get_editor_property(prop))
        except Exception:  # noqa: BLE001
            pass
    try:
        info["built_size"] = [int(a.blueprint_get_size_x()), int(a.blueprint_get_size_y())]
    except Exception:  # noqa: BLE001
        pass
    D["textures"][path.rsplit("/", 1)[-1]] = info

for name in ("MPC_Wind", "M_VegCard_Master", "M_VegCard_Impostor", "M_GroundTerrain",
             "M_Rock_Master", "M_Bark_Master"):
    a = unreal.load_asset("/Game/Environment/Materials/" + name)
    if a is None:
        D["materials"][name] = "missing"
        continue
    info = {"class": a.get_class().get_name()}
    if isinstance(a, unreal.Material):
        info["expressions"] = len(MEL.get_material_expressions(a))
        for prop in ("blend_mode", "two_sided", "opacity_mask_clip_value", "shading_model"):
            try:
                info[prop] = str(a.get_editor_property(prop))
            except Exception:  # noqa: BLE001
                pass
    D["materials"][name] = info

D["material_instances"] = [p.rsplit("/", 1)[-1] for p in assets("/Game/Environment/Materials/Instances")]
D["environment_mb"] = round(sum(os.path.getsize(os.path.join(b, f))
                                for b, _d, fs in os.walk(unreal.Paths.project_dir() + "Content/Environment")
                                for f in fs) / (1024.0 * 1024.0), 2)
with open(OUT, "w", encoding="utf-8") as fh:
    json.dump(D, fh, indent=1, ensure_ascii=False)
unreal.log("E2A_VERIFY wrote " + OUT)
unreal.SystemLibrary.quit_editor()
