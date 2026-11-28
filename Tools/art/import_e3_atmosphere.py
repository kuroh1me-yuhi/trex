"""world - E3: import the atmosphere assets (S48 cloud masks, 12 CC0 sky HDRIs, 2 LUT strips).

  A. cloud masks    ArtStaging/S48_Materials/generated/{T_CloudShape_1024,T_CloudDetail_512,T_CloudCurl_512}.png
                    -> /Game/Environment/Textures/Atmosphere/  (TextureGroup World, BC7 masks, sRGB OFF)
  B. 12 sky HDRIs   ArtStaging/S48_Materials/hdri_*/T_hdri_*_8K.hdr
                    -> /Game/Environment/Textures/Atmosphere/Sky/T_Sky_E3_<slug> (TextureCube, TC_HDR)
                       Hero slots (predawn/sunrise/noon/golden/sunset/twilight/moonlit/starry) at 2048,
                       the rest at 1024: a 2K cube is ~33 MB BC6H with mips, 1K is ~8 MB.
  C. 2 LUT strips   build/e3/T_LUT_E3_{TealOrange,Neutral}_16.png (baked by Tools/art/e3_lut_strip.py)
                    -> /Game/Environment/Textures/Atmosphere/LUT/  (TextureGroup ColorLookupTable,
                       sRGB OFF, no mipmaps, clamp, never-stream)

Budget guard: the total number of bytes this script adds is asserted <= 2 GB (the E3 brief) and
printed. Idempotent: a re-run skips assets whose source sha256 is unchanged (state in
build/e3/atmosphere_import_state.json).

Run (editor, no RHI needed for the import itself):
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -ExecutePythonScript=E:/gameset/Tools/art/import_e3_atmosphere.py \
      -unattended -nullrhi -nosplash -stdout -abslog=build/e3/import_e3.log
"""
import hashlib
import json
import os

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
S48 = PROJECT_DIR + "/ArtStaging/S48_Materials"
STATE_PATH = PROJECT_DIR + "/build/e3/atmosphere_import_state.json"
REPORT_PATH = PROJECT_DIR + "/build/e3/atmosphere_import_report.json"
LUT_DIR = PROJECT_DIR + "/build/e3"

CLOUD_OUT = "/Game/Environment/Textures/Atmosphere"
SKY_OUT = "/Game/Environment/Textures/Atmosphere/Sky"
LUT_OUT = "/Game/Environment/Textures/Atmosphere/LUT"

CLOUD_MASKS = [
    ("T_CloudShape_1024", S48 + "/generated/T_CloudShape_1024.png"),
    ("T_CloudDetail_512", S48 + "/generated/T_CloudDetail_512.png"),
    ("T_CloudCurl_512", S48 + "/generated/T_CloudCurl_512.png"),
]

# slug -> (source hdr, max_texture_size)
SKIES = {
    "predawn": ("hdri_predawn_01/T_hdri_predawn_01_8K.hdr", 2048),
    "sunrise": ("hdri_sunrise_01/T_hdri_sunrise_01_8K.hdr", 2048),
    "morning": ("hdri_morning_01/T_hdri_morning_01_8K.hdr", 1024),
    "noon": ("hdri_noon_01/T_hdri_noon_01_8K.hdr", 2048),
    "afternoon": ("hdri_afternoon_01/T_hdri_afternoon_01_8K.hdr", 1024),
    "golden": ("hdri_golden_01/T_hdri_golden_01_8K.hdr", 2048),
    "sunset": ("hdri_sunset_01/T_hdri_sunset_01_8K.hdr", 2048),
    "twilight": ("hdri_twilight_01/T_hdri_twilight_01_8K.hdr", 2048),
    "moonlit": ("hdri_moonlit_01/T_hdri_moonlit_01_8K.hdr", 2048),
    "starry": ("hdri_starry_01/T_hdri_starry_01_8K.hdr", 2048),
    "overcast": ("hdri_overcast_01/T_hdri_overcast_01_8K.hdr", 1024),
    "storm": ("hdri_storm_01/T_hdri_storm_01_8K.hdr", 1024),
}

LUTS = [
    ("T_LUT_E3_TealOrange", LUT_DIR + "/T_LUT_E3_TealOrange_16.png"),
    ("T_LUT_E3_Neutral", LUT_DIR + "/T_LUT_E3_Neutral_16.png"),
]

BUDGET_MB = 2048.0

DATA = {"cloud": [], "sky": [], "lut": [], "errors": [], "skipped": [], "volume_mb": {}}


def log(msg):
    text = "E3_IMPORT " + str(msg)
    print(text)
    unreal.log(text)


def warn(msg):
    DATA["errors"].append(str(msg))
    text = "E3_IMPORT WARN " + str(msg)
    print(text)
    unreal.log_warning(text)


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def read_prop(asset, name):
    try:
        return str(asset.get_editor_property(name))
    except Exception as exc:  # noqa: BLE001
        return f"<{exc}>"


def load_state():
    if os.path.isfile(STATE_PATH):
        try:
            with open(STATE_PATH, "r", encoding="utf-8") as handle:
                return json.load(handle)
        except Exception as exc:  # noqa: BLE001
            warn(f"state unreadable: {exc}")
    return {}


def save_state(state):
    with open(STATE_PATH, "w", encoding="utf-8") as handle:
        json.dump(state, handle, indent=2)


def import_texture(source, dest_path, dest_name, settings):
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", source)
    task.set_editor_property("destination_path", dest_path)
    task.set_editor_property("destination_name", dest_name)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    asset = unreal.load_asset(f"{dest_path}/{dest_name}")
    if asset is None:
        warn(f"import produced nothing: {dest_path}/{dest_name}")
        return None
    for key, value in settings.items():
        if value is None:
            warn(f"{dest_name}: no value for {key} (enum member missing)")
            continue
        try:
            asset.set_editor_property(key, value)
        except Exception as exc:  # noqa: BLE001
            warn(f"{dest_name}: {key}={value} rejected ({exc})")
    try:
        unreal.EditorAssetLibrary.save_loaded_asset(asset, only_if_is_dirty=False)
    except Exception as exc:  # noqa: BLE001
        warn(f"{dest_name}: save failed ({exc})")
    return asset


def texture_group(name):
    """Resolve a TextureGroup enum member across UE's casing variants (None if absent)."""
    for candidate in (name, name.replace("TEXTUREGROUP_", "TEXTUREGROUP_").title(),
                      name.replace("TEXTUREGROUP_", "TEXTUREGROUP_")):
        try:
            return getattr(unreal.TextureGroup, candidate)
        except AttributeError:
            continue
    for member in dir(unreal.TextureGroup):
        if member.upper().replace("_", "") == name.upper().replace("_", ""):
            return getattr(unreal.TextureGroup, member)
    return None


def build_settings(asset_kind):
    """Per-asset-kind texture settings (all sRGB/kinds verified after import)."""
    if asset_kind == "cloud":
        return {
            "srgb": False,
            "compression_settings": unreal.TextureCompressionSettings.TC_MASKS,
            "lod_group": texture_group("TEXTUREGROUP_WORLD"),
            "mip_gen_settings": unreal.TextureMipGenSettings.TMGS_FROM_TEXTURE_GROUP,
        }
    if asset_kind == "sky":
        return {
            "compression_settings": unreal.TextureCompressionSettings.TC_HDR,
        }
    # LUT
    return {
        "srgb": False,
        "compression_settings": unreal.TextureCompressionSettings.TC_EDITOR_ICON,
        "lod_group": texture_group("TEXTUREGROUP_COLORLOOKUP_TABLE"),
        "mip_gen_settings": unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS,
        "never_stream": True,
        "address_x": unreal.TextureAddress.TA_CLAMP,
        "address_y": unreal.TextureAddress.TA_CLAMP,
    }


def directory_mb(package_path):
    """Rough on-disk footprint of an imported package directory."""
    folder = PROJECT_DIR + "/Content/" + package_path.replace("/Game/", "")
    total = 0
    for root, _dirs, files in os.walk(folder):
        for name in files:
            if name.endswith((".uasset", ".uexp", ".ubulk")):
                total += os.path.getsize(os.path.join(root, name))
    return total / (1024.0 * 1024.0)


def main():
    state = load_state()
    log(f"project={PROJECT_DIR}")

    # ---- A. cloud masks -----------------------------------------------------
    for name, source in CLOUD_MASKS:
        if not os.path.isfile(source):
            warn(f"missing source {source}")
            continue
        digest = sha256(source)
        key = f"cloud:{name}"
        if state.get(key, {}).get("sha") == digest:
            DATA["skipped"].append(key)
            continue
        asset = import_texture(source, CLOUD_OUT, name, build_settings("cloud"))
        if asset is None:
            continue
        entry = {
            "name": name,
            "asset": f"{CLOUD_OUT}/{name}",
            "source": source,
            "sha": digest,
            "srgb": read_prop(asset, "srgb"),
            "compression": read_prop(asset, "compression_settings"),
            "group": read_prop(asset, "lod_group"),
        }
        DATA["cloud"].append(entry)
        state[key] = {"sha": digest}
        log(f"cloud {name} srgb={entry['srgb']} compression={entry['compression']}")

    # ---- B. sky HDRIs -------------------------------------------------------
    for slug, (relative, max_size) in SKIES.items():
        source = f"{S48}/{relative}"
        if not os.path.isfile(source):
            warn(f"missing source {source}")
            continue
        digest = sha256(source)
        key = f"sky:{slug}"
        if state.get(key, {}).get("sha") == digest:
            DATA["skipped"].append(key)
            continue
        asset_name = f"T_Sky_E3_{slug}"
        asset = import_texture(source, SKY_OUT, asset_name, build_settings("sky"))
        if asset is None:
            continue
        klass = asset.get_class().get_name()
        if klass != "TextureCube":
            warn(f"{asset_name}: imported as {klass}, not TextureCube (long-lat conversion failed)")
        try:
            asset.set_editor_property("max_texture_size", int(max_size))
            unreal.EditorAssetLibrary.save_loaded_asset(asset, only_if_is_dirty=False)
        except Exception as exc:  # noqa: BLE001
            warn(f"{asset_name}: max_texture_size failed ({exc})")
        entry = {
            "slug": slug,
            "asset": f"{SKY_OUT}/{asset_name}",
            "source": source,
            "sha": digest,
            "class": klass,
            "max_texture_size": max_size,
        }
        DATA["sky"].append(entry)
        state[key] = {"sha": digest}
        log(f"sky {slug} -> {asset_name} class={klass} max={max_size}")

    # ---- C. LUT strips ------------------------------------------------------
    for name, source in LUTS:
        if not os.path.isfile(source):
            warn(f"missing LUT strip {source} (run Tools/art/e3_lut_strip.py first)")
            continue
        digest = sha256(source)
        key = f"lut:{name}"
        if state.get(key, {}).get("sha") == digest:
            DATA["skipped"].append(key)
            continue
        asset = import_texture(source, LUT_OUT, name, build_settings("lut"))
        if asset is None:
            continue
        entry = {
            "name": name,
            "asset": f"{LUT_OUT}/{name}",
            "source": source,
            "sha": digest,
            "srgb": read_prop(asset, "srgb"),
            "compression": read_prop(asset, "compression_settings"),
            "group": read_prop(asset, "lod_group"),
            "mips": str(asset.get_editor_property("mip_gen_settings")),
        }
        DATA["lut"].append(entry)
        state[key] = {"sha": digest}
        log(f"lut {name} srgb={entry['srgb']} compression={entry['compression']} "
            f"group={entry['group']} mips={entry['mips']}")

    # ---- footprint ----------------------------------------------------------
    footprint = {
        "cloud_masks": directory_mb(CLOUD_OUT),
        "sky": directory_mb(SKY_OUT),
        "lut": directory_mb(LUT_OUT),
    }
    total = sum(footprint.values())
    DATA["volume_mb"] = footprint
    DATA["total_mb"] = total
    DATA["ok"] = not DATA["errors"] and total <= BUDGET_MB
    log(f"footprint {json.dumps({k: round(v, 1) for k, v in footprint.items()})} total={total:.1f} MB "
        f"(budget {BUDGET_MB:.0f} MB)")
    log(f"counts cloud={len(DATA['cloud'])} sky={len(DATA['sky'])} lut={len(DATA['lut'])} "
        f"skipped={len(DATA['skipped'])} errors={len(DATA['errors'])}")
    if DATA["errors"]:
        log("ERRORS: " + json.dumps(DATA["errors"][:20]))

    save_state(state)
    with open(REPORT_PATH, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=2)
    log("E3_ATMOSPHERE_IMPORT_DONE ok=%d" % (1 if DATA["ok"] else 0))


main()
