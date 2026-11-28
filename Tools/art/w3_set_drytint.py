"""Set M_Grass_Dry's DryTint default to the dry-grass colour (hue ~51 deg, brightness x0.9)."""
import unreal

MEL = unreal.MaterialEditingLibrary
mat = unreal.load_asset("/Game/Environment/Materials/M_Grass_Dry")
tint = None
for e in MEL.get_material_expressions(mat):
    if "VectorParameter" in e.get_class().get_name() and \
            str(e.get_editor_property("parameter_name")) == "DryTint":
        tint = e
        break
if tint is None:
    unreal.log_error("W3T no DryTint parameter on M_Grass_Dry")
else:
    tint.set_editor_property("default_value", unreal.LinearColor(1.08, 0.90, 0.46, 1.0))
    MEL.recompile_material(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    c = tint.get_editor_property("default_value")
    unreal.log("W3T DryTint default = %.2f %.2f %.2f" % (c.r, c.g, c.b))
    print("W3T DryTint default = %.2f %.2f %.2f" % (c.r, c.g, c.b))
