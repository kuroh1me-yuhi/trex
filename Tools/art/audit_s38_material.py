"""Print the S38 M_PipePlastic / MI_PipePlastic graph summary (read-only audit)."""
import unreal

MAT = "/Game/Art/Materials"


def dump_material(path):
    mat = unreal.EditorAssetLibrary.load_asset(path)
    print("=== %s" % path)
    print("blend=%s two_sided=%s tlm=%s shading=%s" % (
        mat.get_editor_property("blend_mode"),
        mat.get_editor_property("two_sided"),
        mat.get_editor_property("translucency_lighting_mode"),
        mat.get_editor_property("shading_model")))
    exprs = unreal.MaterialEditingLibrary.get_material_expressions(mat)
    print("expressions=%d" % len(exprs))
    tex = []
    for e in exprs:
        cls = e.get_class().get_name()
        if "TextureSampleParameter2D" in cls:
            t = e.get_editor_property("texture")
            tex.append("%s -> %s (srgb=%s)" % (
                e.get_editor_property("parameter_name"),
                t.get_path_name() if t else "NONE",
                t.get_editor_property("srgb") if t else "-"))
        elif cls in ("MaterialExpressionScalarParameter", "MaterialExpressionVectorParameter"):
            v = e.get_editor_property("default_value")
            print("  %s %s = %s" % (cls.replace("MaterialExpression", ""),
                                    e.get_editor_property("parameter_name"), v))
    for line in tex:
        print("  TEX %s" % line)


dump_material(MAT + "/M_PipePlastic")

mi = unreal.EditorAssetLibrary.load_asset(MAT + "/MI_PipePlastic")
print("=== MI_PipePlastic parent=%s" % mi.get_editor_property("parent").get_path_name())
for p in mi.get_editor_property("scalar_parameter_values"):
    print("  scalar %s = %s" % (p.get_editor_property("parameter_info").get_editor_property("name"),
                                p.get_editor_property("parameter_value")))
for p in mi.get_editor_property("vector_parameter_values"):
    print("  vector %s = %s" % (p.get_editor_property("parameter_info").get_editor_property("name"),
                                p.get_editor_property("parameter_value")))
for p in mi.get_editor_property("texture_parameter_values"):
    t = p.get_editor_property("parameter_value")
    print("  texture %s = %s" % (p.get_editor_property("parameter_info").get_editor_property("name"),
                                 t.get_path_name() if t else "NONE"))
print("S38_AUDIT_DONE")
