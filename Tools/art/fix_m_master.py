"""world - S10.7: repair /Game/Art/Materials/M_Master dangling material inputs.

Background
----------
The S10.3 texture-atlas experiment added a texture branch directly onto M_Master
(AtlasBaseColor/AtlasAO/AtlasRoughness/AtlasMetallic + Desaturation + 3
ComponentMask nodes), then the branch was superseded by the dedicated
M_SM_Atlas master.  The unused graph was left with dangling inputs, so
PCD3D_SM5 compilation failed with:

    Failed to compile Material ... (Node Desaturation) Missing Desaturation input
    (Node ComponentMask) Missing ComponentMask input  (x3)

which makes UE fall back to the Default Material.  The parameter-only graph is
still used by the legacy MI_Body/MI_Dark/MI_Metal/MI_Accent instances
(UseAtlas defaults to 0), so the dangling pins are routed to the BaseColor
parameter (same policy as repair_stock_master() in ue_import_staging.py).
With UseAtlas=0 the atlas branch stays off and the legacy look is unchanged.

Run headless (writes no other asset):

  UnrealEditor-Cmd.exe World.uproject -run=pythonscript \
      -script=Tools/art/fix_m_master.py -unattended -nosplash -nullrhi -stdout

Prints S107_MATERIAL_FIXED <n> and S107_MATERIAL_COMPILE_ERRORS <n>.
"""

import unreal

MAT_PATH = "/Game/Art/Materials/M_Master"
DANGLING_CLASSES = ("MaterialExpressionDesaturation", "MaterialExpressionComponentMask")


def log(message):
    print("S107 " + message)


def main():
    material = unreal.load_asset(MAT_PATH)
    if material is None:
        log("MATERIAL_FIX_FAIL %s missing" % MAT_PATH)
        return 1

    lib = unreal.MaterialEditingLibrary
    base = None
    for node in lib.get_material_expressions(material):
        if node.get_class().get_name() != "MaterialExpressionVectorParameter":
            continue
        try:
            if str(node.get_editor_property("parameter_name")) == "BaseColor":
                base = node
                break
        except Exception:  # noqa: BLE001 - non parameter expression
            continue
    if base is None:
        log("MATERIAL_FIX_FAIL M_Master has no BaseColor parameter")
        return 1

    fixed = 0
    for node in lib.get_material_expressions(material):
        if node.get_class().get_name() not in DANGLING_CLASSES:
            continue
        names = [str(n) for n in lib.get_material_expression_input_names(node)]
        inputs = list(lib.get_inputs_for_material_expression(material, node))
        for index, name in enumerate(names):
            if index < len(inputs) and inputs[index] is not None:
                continue  # already connected
            # The Desaturation color pin is unnamed in the Python API ("None");
            # an empty to_input_name means "first input" in that case.
            input_name = "" if name in ("", "None") else name
            ok = lib.connect_material_expressions(base, "", node, input_name)
            log("CONNECT %s.%s <- BaseColor ok=%d" % (node.get_name(), name or "<first>", 1 if ok else 0))
            if ok:
                fixed += 1

    # Verify: no dangling input left on the repaired nodes.
    remaining = 0
    for node in lib.get_material_expressions(material):
        if node.get_class().get_name() not in DANGLING_CLASSES:
            continue
        for index, src in enumerate(lib.get_inputs_for_material_expression(material, node)):
            if src is None:
                remaining += 1
                log("STILL_DANGLING %s input#%d" % (node.get_name(), index))

    errors = lib.recompile_material(material)
    errors = list(errors) if errors else []
    if errors:
        for error in errors:
            log("COMPILE_ERROR %s" % error)
    saved = unreal.EditorAssetLibrary.save_loaded_asset(material)
    log("MATERIAL_FIXED %d remaining_dangling=%d compile_errors=%d saved=%d"
        % (fixed, remaining, len(errors), 1 if saved else 0))
    if remaining != 0 or errors:
        log("MATERIAL_FIX_FAIL")
        return 1
    log("MATERIAL_FIX_OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
