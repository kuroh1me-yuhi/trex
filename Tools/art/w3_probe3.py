"""W3 probe 3: dump the live M_GroundTerrain_S50 custom node code + parameter list + which
node feeds each texture sample's UV. Writes build/w3/probe3.json."""
import json
import os

import unreal

PROJECT = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
OUT = PROJECT + "/build/w3/probe3.json"
MEL = unreal.MaterialEditingLibrary

D = {"scalars": {}, "vectors": {}, "textures": {}, "custom": {}, "texture_inputs": {},
     "basecolor_chain": [], "errors": []}


def log(m):
    print("W3P3 " + str(m))
    unreal.log("W3P3 " + str(m))


def main():
    mat = unreal.load_asset("/Game/Environment/Materials/M_GroundTerrain_S50")
    exprs = MEL.get_material_expressions(mat)
    by_name = {}
    for e in exprs:
        cls = e.get_class().get_name()
        name = cls
        try:
            if "Parameter" in cls:
                pname = str(e.get_editor_property("parameter_name"))
                name = cls + ":" + pname
                if cls == "MaterialExpressionScalarParameter":
                    D["scalars"][pname] = float(e.get_editor_property("default_value"))
                elif cls == "MaterialExpressionVectorParameter":
                    c = e.get_editor_property("default_value")
                    D["vectors"][pname] = [round(c.r, 3), round(c.g, 3), round(c.b, 3)]
                else:
                    t = e.get_editor_property("texture")
                    D["textures"][pname] = t.get_path_name() if t else None
        except Exception as exc:  # noqa: BLE001
            D["errors"].append("param %s: %r" % (cls, exc))
        if cls == "MaterialExpressionCustom":
            name = "Custom:" + str(e.get_editor_property("description"))
            code = str(e.get_editor_property("code"))
            D["custom"][name] = code
            D["custom"][name + ".inputs"] = [str(x) for x in
                                             MEL.get_material_expression_input_names(e)]
        by_name[e.get_name()] = (e, name)

    # which node feeds each texture sample's UVs input
    for e in exprs:
        if e.get_class().get_name() != "MaterialExpressionTextureSampleParameter2D":
            continue
        pname = str(e.get_editor_property("parameter_name"))
        inputs = MEL.get_material_expression_input_names(e)
        entry = {}
        for i, inp in enumerate(inputs):
            try:
                src = MEL.get_input_node(e, str(inp))
            except Exception:  # noqa: BLE001
                src = None
            if src is not None:
                entry[str(inp)] = src.get_name() + " (" + by_name.get(
                    src.get_name(), (None, src.get_class().get_name()))[1] + ")"
        D["texture_inputs"][pname] = entry

    base = MEL.get_material_property_input_node(mat, unreal.MaterialProperty.MP_BASE_COLOR)
    seen = 0
    node = base
    chain = []
    while node is not None and seen < 12:
        chain.append(node.get_class().get_name() + " " + node.get_name())
        ins = MEL.get_material_expression_input_names(node)
        nxt = None
        for i, inp in enumerate(ins):
            try:
                src = MEL.get_input_node(node, str(inp))
            except Exception:  # noqa: BLE001
                src = None
            if src is not None and "TextureSample" not in src.get_class().get_name() and \
                    "TextureObject" not in src.get_class().get_name():
                nxt = src
                break
        node = nxt
        seen += 1
    D["basecolor_chain"] = chain

    with open(OUT, "w", encoding="utf-8") as fh:
        json.dump(D, fh, indent=1, ensure_ascii=False)
    log("wrote " + OUT)


main()
