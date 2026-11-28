"""Debug: how to read a material expression's connected inputs in UE 5.8 Python."""
import json
import unreal

MEL = unreal.MaterialEditingLibrary
mat = unreal.load_asset("/Game/Environment/Materials/M_W3_TestNoStretch")
D = {"nodes": []}


def describe(node):
    if node is None:
        return None
    cls = node.get_class().get_name()
    try:
        if "Parameter" in cls:
            return cls + ":" + str(node.get_editor_property("parameter_name"))
    except Exception:  # noqa: BLE001
        pass
    return cls + ":" + node.get_name()


for e in MEL.get_material_expressions(mat):
    if e.get_class().get_name() != "MaterialExpressionDivide":
        continue
    entry = {"name": e.get_name(), "inputs": [str(x) for x in
                                              MEL.get_material_expression_input_names(e)]}
    for how in ("prop_a", "method"):
        try:
            if how == "prop_a":
                a = e.get_editor_property("a")
                b = e.get_editor_property("b")
                entry["prop_a"] = {"a": str(a), "b": str(b)}
            else:
                entry[how + "_a"] = describe(MEL.get_input_node(e, "A"))
                entry[how + "_b"] = describe(MEL.get_input_node(e, "B"))
                entry[how + "_0"] = describe(MEL.get_input_node(e, 0))
                entry[how + "_1"] = describe(MEL.get_input_node(e, 1))
        except Exception as exc:  # noqa: BLE001
            entry[how + "_err"] = repr(exc)
    D["nodes"].append(entry)

unreal.log("W3DBG " + json.dumps(D))
print("W3DBG " + json.dumps(D))
