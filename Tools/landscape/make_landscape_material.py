# -*- coding: utf-8 -*-
"""
Create M_Landscape_Ground: the ground material for the 8 km ULandscape.

What it builds (minimum viable, no layer-blend node graph needed):
  * 4 texture *parameters* so the look can be swapped on a material instance:
        GroundGrassA  /Game/StyleHex_Studio/Shared_Resources/Free_Packs/Shared_Terrain/
                      Shared_Terrain_Textures/Terrain_Textures_FSBF/T_Fsbf_Terrain_Grass_1_BC
        GroundGrassB  /Game/FC_Coastal_Landscape/Landscape/LandscapeTextures/T_Grass_05_BC
        GroundSand    /Game/Environment/Textures/Ground/T_ground_sand_08k_D
        GroundRock    /Game/Environment/Textures/Ground/T_ground_gravel_08k_D
    tiled at ~6 m (world-space UV = WorldPosition.XY / 600).
  * MacroNoise texture parameter (/Game/Environment/Textures/Atmosphere/T_CloudCurl_512) sampled at
    ~400 m -> large-scale colour variation + the sand/rock blend masks (its R/G/B channels are
    decorrelated, so one sample drives three different masks).
  * Roughness 0.92, Specular 0.05, Opaque, Default Lit (material defaults, set explicitly where the
    API allows it).

Only the material-editing API is used (unreal.MaterialEditingLibrary + AssetTools), which is the
same pattern as the project's existing Tools/make_gold_outline_material.py.

Run (headless):
    "D:/ue/UE_5.8/Engine/Binaries/Win64/UnrealEditor-Cmd.exe" "E:/gameset/World.uproject" ^
        -ExecCmds="py E:/gameset/Tools/landscape/make_landscape_material.py; quit" -unattended -nosplash

Then assign it to the landscape (Tools/landscape/import_landscape.py LMAP_MODE=apply does that), or
set Landscape Actor -> Landscape Material by hand.
"""
import unreal

PACKAGE = "/Game/Art/Materials"
NAME = "M_Landscape_Ground"
FULL_PATH = PACKAGE + "/" + NAME

TEXTURES = [
    ("GroundGrassA",
     "/Game/StyleHex_Studio/Shared_Resources/Free_Packs/Shared_Terrain/Shared_Terrain_Textures/"
     "Terrain_Textures_FSBF/T_Fsbf_Terrain_Grass_1_BC"),
    ("GroundGrassB", "/Game/FC_Coastal_Landscape/Landscape/LandscapeTextures/T_Grass_05_BC"),
    ("GroundSand", "/Game/Environment/Textures/Ground/T_ground_sand_08k_D"),
    ("GroundRock", "/Game/Environment/Textures/Ground/T_ground_gravel_08k_D"),
]
MACRO_TEXTURE = ("MacroNoise", "/Game/Environment/Textures/Atmosphere/T_CloudCurl_512")

TILE_CM = 600.0          # ~6 m tiling
MACRO_TILE_CM = 40000.0  # ~400 m macro variation
ROUGHNESS = 0.92
SPECULAR = 0.05

mel = unreal.MaterialEditingLibrary
log_prefix = "[LMAP]"


def log(message):
    unreal.log("%s %s" % (log_prefix, message))


def warn(message):
    unreal.log_warning("%s %s" % (log_prefix, message))


def try_set(node, names, value):
    """set_editor_property with fallbacks: never abort the whole material on one renamed property."""
    for name in names:
        try:
            node.set_editor_property(name, value)
            return True
        except Exception:  # noqa: BLE001 - try the next spelling
            continue
    warn("could not set %s on %s" % (names, node.get_class().get_name()))
    return False


def make(material, cls, x, y):
    return mel.create_material_expression(material, cls, x, y)


def link(source, target, target_input, source_output=""):
    mel.connect_material_expressions(source, source_output, target, target_input)


def const(material, value, x, y):
    node = make(material, unreal.MaterialExpressionConstant, x, y)
    node.set_editor_property("r", float(value))
    return node


def mask(material, source, x, y, r=True, g=False, b=False, a=False):
    node = make(material, unreal.MaterialExpressionComponentMask, x, y)
    node.set_editor_property("r", r)
    node.set_editor_property("g", g)
    node.set_editor_property("b", b)
    node.set_editor_property("a", a)
    link(source, node, "")  # single-pin node: "" = first input
    return node


def multiply(material, a, b, x, y):
    node = make(material, unreal.MaterialExpressionMultiply, x, y)
    link(a, node, "A")
    link(b, node, "B")
    return node


def lerp(material, a, b, alpha, x, y):
    node = make(material, unreal.MaterialExpressionLinearInterpolate, x, y)
    link(a, node, "A")
    link(b, node, "B")
    link(alpha, node, "Alpha")
    return node


def scalar_param(material, name, value, x, y):
    node = make(material, unreal.MaterialExpressionScalarParameter, x, y)
    node.set_editor_property("parameter_name", name)
    node.set_editor_property("default_value", float(value))
    return node


def texture_param(material, name, texture_path, uv, x, y):
    if not unreal.EditorAssetLibrary.does_asset_exist(texture_path):
        warn("texture missing, skipped: %s" % texture_path)
        return None
    texture = unreal.EditorAssetLibrary.load_asset(texture_path)
    node = make(material, unreal.MaterialExpressionTextureSampleParameter2D, x, y)
    try_set(node, ["parameter_name"], name)
    try_set(node, ["texture", "Texture"], texture)
    if uv is not None:
        link(uv, node, "UVs")
    return node


def main():
    if unreal.EditorAssetLibrary.does_asset_exist(FULL_PATH):
        log("deleting existing %s" % FULL_PATH)
        unreal.EditorAssetLibrary.delete_asset(FULL_PATH)

    tools = unreal.AssetToolsHelpers.get_asset_tools()
    material = tools.create_asset(NAME, PACKAGE, unreal.Material, unreal.MaterialFactoryNew())
    if material is None:
        warn("create_asset failed")
        return

    # Opaque + Default Lit are the defaults; set them explicitly when the enum is available.
    try:
        material.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    except Exception:  # noqa: BLE001
        pass
    try:
        material.set_editor_property("shading_model",
                                     unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    except Exception:  # noqa: BLE001
        pass

    # world-space UVs: WorldPosition.XY / 600  -> 6 m ground tiling
    world_position = make(material, unreal.MaterialExpressionWorldPosition, -2000, 0)
    world_xy = mask(material, world_position, -1800, 0, r=True, g=True)
    tile_uv = multiply(material, world_xy, const(material, 1.0 / TILE_CM, -1800, 160), -1550, 40)
    macro_uv = multiply(material, world_xy, const(material, 1.0 / MACRO_TILE_CM, -1800, 320),
                        -1550, 200)
    log("world-space UVs built (tiling %.0f cm, macro %.0f cm)" % (TILE_CM, MACRO_TILE_CM))

    # the four ground layers
    layers = {}
    for index, (parameter, texture_path) in enumerate(TEXTURES):
        layers[parameter] = texture_param(material, parameter, texture_path, tile_uv,
                                          -1200, index * 220)
    macro = texture_param(material, MACRO_TEXTURE[0], MACRO_TEXTURE[1], macro_uv, -1200, 1000)

    if layers.get("GroundGrassA") is None:
        warn("the grass texture is missing - nothing to build, aborting")
        return
    if macro is None:
        warn("macro noise texture missing - falling back to a flat tint")
        tint = const(material, 1.0, -600, 1200)
        macro_mask_r = macro_mask_g = macro_mask_b = tint
    else:
        # one sample, three decorrelated masks (R/G/B)
        macro_mask_r = mask(material, macro, -950, 1000, r=True)
        macro_mask_g = mask(material, macro, -950, 1150, g=True)
        macro_mask_b = mask(material, macro, -950, 1300, b=True)

    # grass A -> grass B (channel G, full range)
    blend = layers.get("GroundGrassA")
    if layers.get("GroundGrassB") is not None:
        blend = lerp(material, blend, layers["GroundGrassB"], macro_mask_g, -700, 100)
    # + sand, subtle (channel B * 0.4)
    if layers.get("GroundSand") is not None:
        sand_alpha = multiply(material, macro_mask_b, const(material, 0.40, -900, 1500), -700, 1500)
        blend = lerp(material, blend, layers["GroundSand"], sand_alpha, -450, 300)
    # + rock, subtle (channel R * 0.25)
    if layers.get("GroundRock") is not None:
        rock_alpha = multiply(material, macro_mask_r, const(material, 0.25, -900, 1700), -700, 1700)
        blend = lerp(material, blend, layers["GroundRock"], rock_alpha, -200, 500)

    # large-scale colour variation: tint between 0.80 and 1.15 grey, driven by the macro mask
    dark = make(material, unreal.MaterialExpressionConstant3Vector, -700, 2000)
    try_set(dark, ["constant", "Constant"], unreal.LinearColor(0.80, 0.78, 0.74, 1.0))
    bright = make(material, unreal.MaterialExpressionConstant3Vector, -700, 2150)
    try_set(bright, ["constant", "Constant"], unreal.LinearColor(1.15, 1.12, 1.05, 1.0))
    tint = lerp(material, dark, bright, macro_mask_r, -400, 2000)
    base_color = multiply(material, blend, tint, 100, 800)

    mel.connect_material_property(base_color, "", unreal.MaterialProperty.MP_BASE_COLOR)
    # Roughness / specular are scalar parameters, so an MI can retune them without a recompile.
    roughness = scalar_param(material, "GroundRoughness", ROUGHNESS, 100, 1000)
    specular = scalar_param(material, "GroundSpecular", SPECULAR, 100, 1100)
    mel.connect_material_property(roughness, "", unreal.MaterialProperty.MP_ROUGHNESS)
    mel.connect_material_property(specular, "", unreal.MaterialProperty.MP_SPECULAR)

    mel.layout_material_expressions(material)
    mel.recompile_material(material)
    unreal.EditorAssetLibrary.save_loaded_asset(material)
    log("created %s (base colour = 4-layer blend x macro tint, roughness %.2f, specular %.2f)"
        % (FULL_PATH, ROUGHNESS, SPECULAR))


main()
