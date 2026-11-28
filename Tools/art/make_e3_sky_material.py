"""world - E3: build the HDRI sky-dome material (/Game/Environment/Atmosphere/M_SkyDome_HDRI).

The S48 sky pack is 12 equirectangular captures (they include photo ground in the lower half).
The E3 acceptance views are all above the horizon, so the dome:
  * samples the cubemap with the world reflection vector (view direction),
  * rotates that vector around Z by `SkyYaw` (aligns the HDRI sun with the directional light),
  * fades to a `HorizonColor` below `HorizonFade` so the photo ground never shows through the
    procedural terrain,
  * multiplies by `SkyIntensity` (the project renders with a manual +10 EV exposure, so a
    physical sky HDRI needs a scale factor),
  * is Unlit + IsSky, i.e. drawn at the far plane and skipped by aerial perspective.

Parameters exposed to C++ (AFactorySceneLighting::ApplySkyDomeParameters):
  SkyCubemap (cube), SkyIntensity (scalar), SkyYaw (scalar, degrees), HorizonFade (scalar),
  HorizonColor (vector)

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -ExecutePythonScript=E:/gameset/Tools/art/make_e3_sky_material.py \
      -unattended -nullrhi -nosplash -stdout -abslog=build/e3/make_sky_material.log
Env:
  E3_SKY_DOME_INTENSITY   default SkyIntensity (0.02)
"""
import json
import os

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
PATH = "/Game/Environment/Atmosphere"
NAME = "M_SkyDome_HDRI"
REPORT = PROJECT_DIR + "/build/e3/sky_material_report.json"
INTENSITY = float(os.environ.get("E3_SKY_DOME_INTENSITY") or 0.02)

DATA = {"material": f"{PATH}/{NAME}", "intensity": INTENSITY, "nodes": 0, "errors": [], "ok": False}


def log(msg):
    text = "E3_SKYMAT " + str(msg)
    print(text)
    unreal.log(text)


def warn(msg):
    DATA["errors"].append(str(msg))
    text = "E3_SKYMAT WARN " + str(msg)
    print(text)
    unreal.log_warning(text)


def main():
    mel = unreal.MaterialEditingLibrary
    asset = unreal.load_asset(f"{PATH}/{NAME}")
    if asset is None:
        factory = unreal.MaterialFactoryNew()
        asset = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
            NAME, PATH, unreal.Material, factory)
        if asset is None:
            raise RuntimeError("could not create M_SkyDome_HDRI")
        log("created material")
    else:
        # idempotent rebuild: wipe the expression graph
        for expr in list(mel.get_material_expressions(asset)):
            mel.delete_material_expression(asset, expr)
        log("cleared existing graph")

    def setprop(obj, names, value):
        for name in names:
            try:
                obj.set_editor_property(name, value)
                return True
            except Exception:  # noqa: BLE001
                continue
        warn(f"property {names} = {value} rejected")
        return False

    setprop(asset, ["material_domain"], unreal.MaterialDomain.MD_SURFACE)
    setprop(asset, ["shading_model"], unreal.MaterialShadingModel.MSM_UNLIT)
    setprop(asset, ["blend_mode"], unreal.BlendMode.BLEND_OPAQUE)
    setprop(asset, ["two_sided"], True)
    # "Is Sky": unlit+opaque sky dome, drawn at the far plane without aerial perspective
    if not setprop(asset, ["is_sky", "b_is_sky"], True):
        log("NOTE: is_sky not settable from Python in this build; the dome still renders as an "
            "opaque unlit sphere (fog applies)")

    def expr(cls, x, y):
        node = mel.create_material_expression(asset, cls, x, y)
        if node is None:
            raise RuntimeError(f"could not create {cls}")
        return node

    def connect(src, dst, dst_input):
        if not mel.connect_material_expressions(src, "", dst, dst_input):
            warn(f"connect {src.get_class().get_name()} -> {dst.get_class().get_name()}.{dst_input} failed")

    # ---- inputs ----
    cube = expr(unreal.MaterialExpressionTextureSampleParameterCube, -1400, -400)
    setprop(cube, ["parameter_name"], "SkyCubemap")
    intensity = expr(unreal.MaterialExpressionScalarParameter, -1400, -100)
    setprop(intensity, ["parameter_name"], "SkyIntensity")
    setprop(intensity, ["default_value"], INTENSITY)
    yaw_deg = expr(unreal.MaterialExpressionScalarParameter, -1900, 300)
    setprop(yaw_deg, ["parameter_name"], "SkyYaw")
    setprop(yaw_deg, ["default_value"], 0.0)
    fade = expr(unreal.MaterialExpressionScalarParameter, -1900, 700)
    setprop(fade, ["parameter_name"], "HorizonFade")
    setprop(fade, ["default_value"], 0.06)
    horizon = expr(unreal.MaterialExpressionVectorParameter, -1900, 900)
    setprop(horizon, ["parameter_name"], "HorizonColor")
    setprop(horizon, ["default_value"], unreal.LinearColor(0.30, 0.36, 0.48, 1.0))

    view = expr(unreal.MaterialExpressionReflectionVectorWS, -1900, -400)

    # ---- yaw rotation of the view vector around Z ----
    xy = expr(unreal.MaterialExpressionComponentMask, -1650, -400)
    setprop(xy, ["r"], True)
    setprop(xy, ["g"], True)
    setprop(xy, ["b"], False)
    setprop(xy, ["a"], False)
    connect(view, xy, "")

    mask_r = expr(unreal.MaterialExpressionComponentMask, -1650, -200)
    setprop(mask_r, ["r"], True)
    setprop(mask_r, ["g"], False)
    connect(view, mask_r, "")
    mask_g = expr(unreal.MaterialExpressionComponentMask, -1650, -60)
    setprop(mask_g, ["r"], False)
    setprop(mask_g, ["g"], True)
    connect(view, mask_g, "")
    mask_b = expr(unreal.MaterialExpressionComponentMask, -1650, 40)
    setprop(mask_b, ["r"], False)
    setprop(mask_b, ["g"], False)
    setprop(mask_b, ["b"], True)
    connect(view, mask_b, "")

    yx = expr(unreal.MaterialExpressionAppendVector, -1450, -130)
    connect(mask_g, yx, "A")
    connect(mask_r, yx, "B")

    radians = expr(unreal.MaterialExpressionMultiply, -1700, 400)
    connect(yaw_deg, radians, "A")
    pi_over_180 = expr(unreal.MaterialExpressionConstant, -1900, 520)
    setprop(pi_over_180, ["r"], 0.017453292)
    connect(pi_over_180, radians, "B")

    cos_node = expr(unreal.MaterialExpressionCosine, -1500, 320)
    connect(radians, cos_node, "")
    sin_node = expr(unreal.MaterialExpressionSine, -1500, 460)
    connect(radians, sin_node, "")

    term_a = expr(unreal.MaterialExpressionMultiply, -1250, -400)
    connect(xy, term_a, "A")
    connect(cos_node, term_a, "B")

    term_b = expr(unreal.MaterialExpressionMultiply, -1250, -200)
    connect(yx, term_b, "A")
    connect(sin_node, term_b, "B")

    sign = expr(unreal.MaterialExpressionConstant2Vector, -1450, -280)
    setprop(sign, ["r"], -1.0)
    setprop(sign, ["g"], 1.0)
    term_c = expr(unreal.MaterialExpressionMultiply, -1050, -220)
    connect(term_b, term_c, "A")
    connect(sign, term_c, "B")

    rotated = expr(unreal.MaterialExpressionAdd, -880, -330)
    connect(term_a, rotated, "A")
    connect(term_c, rotated, "B")

    direction = expr(unreal.MaterialExpressionAppendVector, -720, -330)
    connect(rotated, direction, "A")
    connect(mask_b, direction, "B")
    # the cube sample's direction pin is named differently across engine versions
    connected = False
    for pin in ("Coordinates", "UVs", "Coords", ""):
        if mel.connect_material_expressions(direction, "", cube, pin):
            connected = True
            log(f"cube direction connected on pin '{pin}'")
            break
    if not connected:
        warn("cube direction pin not found (dome falls back to the implicit reflection vector; "
             "SkyYaw is then a no-op)")

    # ---- horizon fade: below z = 0 blend into HorizonColor ----
    fade_num = expr(unreal.MaterialExpressionSubtract, -1250, 620)
    connect(fade, fade_num, "A")
    connect(mask_b, fade_num, "B")
    fade_div = expr(unreal.MaterialExpressionDivide, -1050, 620)
    connect(fade_num, fade_div, "A")
    connect(fade, fade_div, "B")
    fade_sat = expr(unreal.MaterialExpressionSaturate, -880, 620)
    connect(fade_div, fade_sat, "")

    sky_rgb = expr(unreal.MaterialExpressionMultiply, -600, -200)
    connect(cube, sky_rgb, "A")
    connect(intensity, sky_rgb, "B")

    faded = expr(unreal.MaterialExpressionLinearInterpolate, -420, -100)
    connect(sky_rgb, faded, "A")
    connect(horizon, faded, "B")
    connect(fade_sat, faded, "Alpha")

    ok_emissive = mel.connect_material_property(faded, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    if not ok_emissive:
        warn("connect to Emissive Color failed")

    try:
        mel.recompile_material(asset)
    except Exception as exc:  # noqa: BLE001
        warn(f"recompile: {exc}")
    try:
        errors = mel.recompile_material(asset)
        DATA["compile_errors"] = [str(e) for e in errors] if errors else []
    except Exception:  # noqa: BLE001
        pass
    DATA["nodes"] = len(mel.get_material_expressions(asset))
    try:
        unreal.EditorAssetLibrary.save_loaded_asset(asset, only_if_is_dirty=False)
    except Exception as exc:  # noqa: BLE001
        warn(f"save: {exc}")
        raise
    DATA["ok"] = not DATA["errors"]
    log(f"nodes={DATA['nodes']} intensity={INTENSITY} ok={DATA['ok']} errors={len(DATA['errors'])}")
    if DATA["errors"]:
        log("ERRORS " + json.dumps(DATA["errors"]))
    with open(REPORT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=2)


main()
