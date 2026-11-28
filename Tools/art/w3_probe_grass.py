"""Check M_Grass_Dry: DryTint parameter present, and what node drives MP_BaseColor."""
import json
import unreal

MEL = unreal.MaterialEditingLibrary
out = {}
for path in ("/Game/Environment/Materials/M_Grass_Dry",
             "/Game/Realistic/Materials/S28/M_S28_grass_medium_01"):
    mat = unreal.load_asset(path)
    e = {"loaded": mat is not None}
    if mat is None:
        out[path] = e
        continue
    try:
        e["vectors"] = {str(p.get_editor_property("parameter_name")): [
            round(p.get_editor_property("default_value").r, 3),
            round(p.get_editor_property("default_value").g, 3),
            round(p.get_editor_property("default_value").b, 3)]
            for p in mat.get_editor_property("vector_parameters")}
    except Exception as exc:  # noqa: BLE001
        e["vectors_err"] = repr(exc)
    try:
        e["textures"] = {str(p.get_editor_property("parameter_name")):
                         (p.get_editor_property("texture").get_path_name()
                          if p.get_editor_property("texture") else None)
                         for p in mat.get_editor_property("texture_parameters")}
    except Exception as exc:  # noqa: BLE001
        e["textures_err"] = repr(exc)
    try:
        src = MEL.get_material_property_input_node(mat, unreal.MaterialProperty.MP_BASE_COLOR)
        e["basecolor_node"] = src.get_class().get_name() + " " + src.get_name() if src else None
        if src is not None:
            e["basecolor_inputs"] = [str(x) for x in MEL.get_material_expression_input_names(src)]
    except Exception as exc:  # noqa: BLE001
        e["basecolor_err"] = repr(exc)
    try:
        e["expressions"] = [x.get_class().get_name() + (
            ":" + str(x.get_editor_property("parameter_name"))
            if "Parameter" in x.get_class().get_name() else "")
            for x in MEL.get_material_expressions(mat)]
    except Exception as exc:  # noqa: BLE001
        e["expr_err"] = repr(exc)
    out[path] = e
unreal.log("W3G " + json.dumps(out))
print("W3G " + json.dumps(out))
