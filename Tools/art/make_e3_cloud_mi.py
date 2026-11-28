"""world - E3: build the volumetric-cloud material instance on the engine cloud shader.

The engine ships a full 280-node volumetric cloud shader
(/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud, Material Domain = Volume, additive).
Its shape is driven by parameters + texture parameters, so E3 does not re-invent the shader: it
creates ONE persistent MaterialInstanceConstant and drives the documented parameters from C++
(UMaterialInstanceDynamic on top of it), which is what makes coverage / layer height / wind
offsets tunable at runtime.

Parameter meanings taken from the material's own parameter metadata:
  Cloud_GlobalCoverage   scalar  -0.2 default; higher = more sky covered
  Cloud_GlobalDensity    scalar   0.008 default extinction scale
  Layout_CloudType       vector   RGB = per-type weights, A = type count
  Layout_WindControls    vector   XYZ wind strength per axis, A = uniform strength
  Noise1/2/3_Coordinates vector   noise zoom/bias per octave
  Cloud_AlbedoColor      vector   RGB albedo, A = light-occlusion strength
  Layout_GlobalCloudMask / Layout_CloudGlobalPattern / Layout_CloudHeightProfile  texture params
                                  (engine defaults are 1x1 black; E3 optionally binds the S48
                                   S48 masks here, see E3_CLOUD_TEX)

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -ExecutePythonScript=E:/gameset/Tools/art/make_e3_cloud_mi.py \
      -unattended -nullrhi -nosplash -stdout -abslog=build/e3/make_cloud_mi.log
Env:
  E3_CLOUD_TEX=0|1   bind the S48 masks to the material's texture parameters (default 0)
  E3_CLOUD_COVERAGE  override Cloud_GlobalCoverage (default 0.55)
  E3_CLOUD_DENSITY   override Cloud_GlobalDensity (default 0.012)
"""
import json
import os

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
PARENT = "/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud"
MIC_PATH = "/Game/Environment/Atmosphere"
MIC_NAME = "MI_Cloud_E3"
REPORT = PROJECT_DIR + "/build/e3/cloud_mi_report.json"

BIND_TEX = (os.environ.get("E3_CLOUD_TEX") or "0").strip() not in ("0", "", "false", "False")
COVERAGE = float(os.environ.get("E3_CLOUD_COVERAGE") or 0.55)
DENSITY = float(os.environ.get("E3_CLOUD_DENSITY") or 0.012)

SHAPE = "/Game/Environment/Textures/Atmosphere/T_CloudShape_1024"
DETAIL = "/Game/Environment/Textures/Atmosphere/T_CloudDetail_512"
CURL = "/Game/Environment/Textures/Atmosphere/T_CloudCurl_512"

DATA = {"mic": f"{MIC_PATH}/{MIC_NAME}", "parent": PARENT, "bind_textures": BIND_TEX,
        "scalars": {}, "vectors": {}, "textures": {}, "errors": [], "ok": False}


def log(msg):
    text = "E3_CLOUD " + str(msg)
    print(text)
    unreal.log(text)


def warn(msg):
    DATA["errors"].append(str(msg))
    text = "E3_CLOUD WARN " + str(msg)
    print(text)
    unreal.log_warning(text)


def linear(r, g, b, a):
    return unreal.LinearColor(r, g, b, a)


def ensure_mic():
    asset = unreal.load_asset(f"{MIC_PATH}/{MIC_NAME}")
    if asset is None:
        factory = unreal.MaterialInstanceConstantFactoryNew()
        tools = unreal.AssetToolsHelpers.get_asset_tools()
        asset = tools.create_asset(MIC_NAME, MIC_PATH, unreal.MaterialInstanceConstant, factory)
        if asset is None:
            raise RuntimeError("could not create MI_Cloud_E3")
        log(f"created {MIC_PATH}/{MIC_NAME}")
    parent = unreal.load_asset(PARENT)
    if parent is None:
        raise RuntimeError(f"missing parent material {PARENT}")
    unreal.MaterialEditingLibrary.set_material_instance_parent(asset, parent)
    return asset


def main():
    asset = ensure_mic()
    mel = unreal.MaterialEditingLibrary

    scalars = {
        "Cloud_GlobalCoverage": COVERAGE,
        "Cloud_GlobalDensity": DENSITY,
        "Layout_CloudGlobalScale": 256.0,
        "StormClouds": 0.0,
    }
    for name, value in scalars.items():
        try:
            mel.set_material_instance_scalar_parameter_value(asset, name, float(value))
            DATA["scalars"][name] = float(value)
        except Exception as exc:  # noqa: BLE001
            warn(f"scalar {name}: {exc}")

    vectors = {
        "Cloud_AlbedoColor": linear(0.98, 0.98, 0.98, 0.5),
        "Layout_WindControls": linear(1.0, 1.0, 0.35, 0.4),
        "Layout_CloudType": linear(1.0, 1.0, 1.0, 2.0),
        "Layout_CloudPerTypeScale": linear(1.0, 1.0, 1.0, 1.0),
        "Layout_CloudTypeMask": linear(0.0, 0.0, 0.0, 1.0),
        "Layout_GlobalTexturePlacement": linear(0.0, 0.0, 0.0, 0.0),
        "Noise1_Coordinates": linear(4.167, 4.444, 9.091, 7.0),
        "Noise2_Coordinates": linear(60.0, 60.0, 75.0, -6.0),
        "Noise3_Coordinates": linear(30.0, 40.0, 25.0, 8.0),
        "Noise_Bias": linear(0.5, 0.8, 0.5, 0.0),
        "Noise_Strength": linear(0.8, 0.08, 0.03, 2.5),
        "Noise3_MultChannel": linear(0.0, 0.0, 1.0, 0.4),
        "Multiscatter_Controls": linear(0.66, 0.25, 0.18, 1.0),
        "Phase_Controls": linear(0.8, 0.1667, 0.575, 1.0),
    }
    for name, value in vectors.items():
        try:
            mel.set_material_instance_vector_parameter_value(asset, name, value)
            DATA["vectors"][name] = [value.r, value.g, value.b, value.a]
        except Exception as exc:  # noqa: BLE001
            warn(f"vector {name}: {exc}")

    # S48 masks -> the material's two "global pattern" style texture slots. The bindings are
    # semantic, not guessed by name:
    #   Layout_GlobalCloudMask    <- T_CloudShape_1024 (R = perlin-worley base shape, G/B/A erosion)
    #   Layout_CloudHeightProfile <- T_CloudDetail_512 (single-channel high frequency detail)
    #   Layout_CloudGlobalPattern <- T_CloudCurl_512   (RG = 2D curl flow, used for the wind offset)
    if BIND_TEX:
        binds = {
            "Layout_GlobalCloudMask": SHAPE,
            "Layout_CloudHeightProfile": DETAIL,
            "Layout_CloudGlobalPattern": CURL,
        }
        for name, path in binds.items():
            tex = unreal.load_asset(path)
            if tex is None:
                warn(f"texture {name}: missing {path}")
                continue
            try:
                mel.set_material_instance_texture_parameter_value(asset, name, tex)
                DATA["textures"][name] = path
            except Exception as exc:  # noqa: BLE001
                warn(f"texture {name}: {exc}")

    try:
        unreal.EditorAssetLibrary.save_loaded_asset(asset, only_if_is_dirty=False)
    except Exception as exc:  # noqa: BLE001
        warn(f"save failed: {exc}")
        raise

    DATA["ok"] = not DATA["errors"]
    log("params " + json.dumps({"scalars": DATA["scalars"], "textures": DATA["textures"]}))
    log(f"saved {MIC_PATH}/{MIC_NAME} ok={DATA['ok']} errors={len(DATA['errors'])}")
    with open(REPORT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=2)


main()
