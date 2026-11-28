"""world - S18 interaction highlight material (M_Highlight).

A tiny unlit additive material used by AFactoryInteractionHighlight:
the target mesh is drawn again as a slightly scaled shell, so the
silhouette glows cyan without needing a post-process asset.

Run:
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -run=pythonscript \
      -script=Tools/art/make_highlight_material.py -unattended -nullrhi -nosplash -stdout
"""
import unreal

DEST = "/Game/Art/Materials"
NAME = "M_Highlight"
PATH = DEST + "/" + NAME

tools = unreal.AssetToolsHelpers.get_asset_tools()
material = unreal.load_asset(PATH)
if material is None:
    material = tools.create_asset(NAME, DEST, unreal.Material, unreal.MaterialFactoryNew())
if material is None:
    raise RuntimeError("could not create " + PATH)

material.set_editor_property("material_domain", unreal.MaterialDomain.MD_SURFACE)
material.set_editor_property("blend_mode", unreal.BlendMode.BLEND_ADDITIVE)
material.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
material.set_editor_property("two_sided", True)
try:
    material.set_editor_property("blendable_output_alpha", False)
except Exception:
    pass

lib = unreal.MaterialEditingLibrary
for expression in lib.get_material_expressions(material):
    lib.delete_material_expression(material, expression)

tint = lib.create_material_expression(material, unreal.MaterialExpressionVectorParameter, -460, 120)
tint.set_editor_property("parameter_name", "Tint")
tint.set_editor_property("default_value", unreal.LinearColor(0.0, 0.35, 1.0, 1.0))

intensity = lib.create_material_expression(material, unreal.MaterialExpressionScalarParameter, -460, -80)
intensity.set_editor_property("parameter_name", "Intensity")
intensity.set_editor_property("default_value", 1.40)

multiply = lib.create_material_expression(material, unreal.MaterialExpressionMultiply, -180, 0)
lib.connect_material_expressions(tint, "", multiply, "A")
lib.connect_material_expressions(intensity, "", multiply, "B")
lib.connect_material_property(multiply, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)

opacity = lib.create_material_expression(material, unreal.MaterialExpressionConstant, -180, -240)
opacity.set_editor_property("r", 1.0)
lib.connect_material_property(opacity, "", unreal.MaterialProperty.MP_OPACITY)
lib.layout_material_expressions(material)
lib.recompile_material(material)
unreal.EditorAssetLibrary.save_loaded_asset(material)
unreal.log("S18HIGHLIGHT_OK " + material.get_path_name())
unreal.SystemLibrary.quit_editor()
