# world - S21: import one CC0 sky HDRI as a long-lat UTextureCube for SkyLight.
#
# Source: G:\ResourceLibrary\hdri (S20.1 already downloaded the Poly Haven CC0
# package; this script only READS G:). Destination is S21's own lighting area
# /Game/Art/Lighting/HDRI, never Content/Realistic (owned by S20.1, see game/19
# R-19-4).
#
# UE 5.8 imports .hdr as a long-lat cubemap by default (Interchange texture
# pipeline: FileExtensionsToImportAsLongLatCubemap = {"hdr"}), so the imported
# asset is a UTextureCube that USkyLightComponent::SetCubemap accepts.
#
# Usage (headless editor, same pattern as Tools/art/make_terrain_material.py):
#   UnrealEditor-Cmd.exe World.uproject -run=pythonscript -script=Tools\art\import_s21_hdri.py
#     -unattended -nullrhi -nosplash -log -abslog=build\s21-hdri-import.log
import os

import unreal

DEST_PATH = "/Game/Art/Lighting/HDRI"
ASSET_NAME = "T_Sky_Dusk"
# 8K CC0 dusk sky (Poly Haven). Fallback: 4K overcast farmland.
CANDIDATES = [
    (r"G:\ResourceLibrary\hdri\ph_kiara_9_dusk_8k\kiara_9_dusk_8k.hdr", 2048),
    (r"G:\ResourceLibrary\hdri\ph_farmland_overcast_4k\farmland_overcast_4k.hdr", 2048),
]


def log(message):
    unreal.log(f"[S21][HDRI] {message}")


def import_one(source, max_size):
    if not os.path.isfile(source):
        log(f"missing source: {source}")
        return None
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", source)
    task.set_editor_property("destination_path", DEST_PATH)
    task.set_editor_property("destination_name", ASSET_NAME)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    log(f"importing {source} -> {DEST_PATH}/{ASSET_NAME} (max_texture_size={max_size})")
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])

    asset_path = f"{DEST_PATH}/{ASSET_NAME}"
    asset = unreal.load_asset(asset_path)
    if asset is None:
        log("load_asset returned None")
        return None
    log(f"imported class={asset.get_class().get_name()}")
    if not isinstance(asset, unreal.TextureCube):
        log("ERROR: asset is not a TextureCube (hdr long-lat import failed?)")
        return None

    # Keep memory sane: an 8K equirect would otherwise become a 4096 cube
    # (~134 MB BC6H incl. mips). 2048 is plenty for a sky light + reflections.
    try:
        asset.set_editor_property("max_texture_size", int(max_size))
    except Exception as exc:  # noqa: BLE001 - property name differs between versions
        log(f"max_texture_size not set: {exc}")
    try:
        asset.set_editor_property("srgb", False)
    except Exception as exc:  # noqa: BLE001
        log(f"srgb not set: {exc}")
    try:
        asset.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_HDR)
    except Exception as exc:  # noqa: BLE001
        log(f"compression not set: {exc}")
    try:
        unreal.EditorAssetLibrary.save_loaded_asset(asset, only_if_is_dirty=False)
    except Exception as exc:  # noqa: BLE001
        log(f"save failed: {exc}")
        return None

    try:
        size_x = asset.get_editor_property("max_texture_size")
        srgb = asset.get_editor_property("srgb")
        compression = asset.get_editor_property("compression_settings")
        log(f"OK path={asset_path} max_texture_size={size_x} srgb={srgb} compression={compression}")
    except Exception as exc:  # noqa: BLE001
        log(f"OK path={asset_path} (property read failed: {exc})")
    return asset_path


def main():
    for source, max_size in CANDIDATES:
        result = import_one(source, max_size)
        if result:
            log(f"S21_HDRI_IMPORT_OK {result} source={source}")
            return
    log("S21_HDRI_IMPORT_FAILED all candidates failed")
    raise RuntimeError("S21 HDRI import failed")


main()
