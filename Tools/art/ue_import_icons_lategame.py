"""Import only the 22 late-game item icons added for 清单第 3 项.

Headless UE 5.8 python script. Imports Art/Icons/T_Icon_<late-game>.png into
/Game/Art/Icons as UI textures. Mirrors ue_import.py::import_icon exactly so the
runtime FactoryUI::GetItemIcon() LoadObject() finds them.

Run:
  UnrealEditor-Cmd.exe World.uproject -run=pythonscript \
      -script=Tools/art/ue_import_icons_lategame.py -unattended -nosplash -nullrhi -stdout

Writes build/art/icon_import_result.json with the per-icon status.
"""

import json
import os
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
ART_DIR = PROJECT_DIR + "/Art"
ICON_DEST = "/Game/Art/Icons"
RESULT_PATH = PROJECT_DIR + "/build/art/icon_import_result.json"

# Exactly the 22 keys added to artkit.ITEMS for the missing late-game icons.
KEYS = [
    "titanium_ore", "titanium_ingot", "helium3", "antimatter", "orbital_alloy",
    "megastructure_frame", "rocket_fuel", "satellite_part", "drone_part",
    "elevator_cable", "research_satellite", "launch_pad", "orbital_core",
    "solar_satellite", "asteroid_miner", "drone_port", "space_elevator",
    "particle_collider", "restart_array_node", "refinery", "splitter", "merger",
]

result = {"imported": [], "failed": []}
for key in KEYS:
    name = "T_Icon_" + key
    png = ART_DIR + "/Icons/" + name + ".png"
    try:
        if not os.path.exists(png.replace("/", "\\")):
            result["failed"].append(name + ":missing")
            continue
        task = unreal.AssetImportTask()
        task.filename = png
        task.destination_path = ICON_DEST
        task.destination_name = name
        task.automated = True
        task.replace_existing = True
        task.save = False
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
        texture = unreal.load_asset(ICON_DEST + "/" + name)
        if texture is None:
            result["failed"].append(name + ":no-asset")
            continue
        texture.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_UI)
        texture.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_EDITOR_ICON)
        texture.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
        texture.set_editor_property("srgb", True)
        unreal.EditorAssetLibrary.save_loaded_asset(texture)
        result["imported"].append(name)
    except Exception:
        result["failed"].append(name + ":crash " + traceback.format_exc())

os.makedirs(os.path.dirname(RESULT_PATH.replace("/", "\\")), exist_ok=True)
with open(RESULT_PATH.replace("/", "\\"), "w", encoding="utf-8") as handle:
    json.dump(result, handle, ensure_ascii=False, indent=2)
print("ICON_IMPORT_DONE imported=%d failed=%d" % (len(result["imported"]), len(result["failed"])))
