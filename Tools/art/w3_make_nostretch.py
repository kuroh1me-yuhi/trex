"""W3 probe 5: isolate the `planar_uv(stretch=True)` term.

The E2c/E6 ground graph divides world XY by `Tiling * max(Nz, 0.4)` (Nz = VertexNormalWS.z) to
keep detail density on steep faces. On the terrain's micro-relief this scales the UV per pixel;
where Nz crosses the 0.4 clamp the derivative jumps, which is the herringbone band hypothesis.

This script duplicates the master, rewires every UV Divide's B input straight to its tiling
scalar parameter (stretch removed), and creates an MI that uses the copy. Nothing is deleted.
"""
import json
import os

import unreal

PROJECT = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
OUT = PROJECT + "/build/w3/probe5.json"
MAT = "/Game/Environment/Materials"
INST = MAT + "/Instances"
EAL = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
D = {"rewired": [], "skipped": [], "errors": []}


def log(m):
    print("W3P5 " + str(m))
    unreal.log("W3P5 " + str(m))


def describe(node):
    cls = node.get_class().get_name()
    try:
        if "Parameter" in cls:
            return cls + ":" + str(node.get_editor_property("parameter_name"))
    except Exception:  # noqa: BLE001
        pass
    return cls + ":" + node.get_name()


def main():
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    src_mat = MAT + "/M_GroundTerrain_S50"
    dst_mat = MAT + "/M_W3_TestNoStretch"
    if EAL.does_asset_exist(dst_mat):
        mat = unreal.load_asset(dst_mat)
        D["skipped"].append("material exists")
    else:
        mat = EAL.duplicate_asset(src_mat, dst_mat)
    if mat is None:
        D["errors"].append("duplicate material failed")
    else:
        exprs = MEL.get_material_expressions(mat)
        for node in exprs:
            if node.get_class().get_name() != "MaterialExpressionDivide":
                continue
            out_names = [str(x) for x in MEL.get_material_expression_output_names(node)]
            # which Divide is a UV divide? its B input is the (tiling*Nz) multiply
            try:
                b_src = MEL.get_input_node(node, "B")
            except Exception:  # noqa: BLE001
                b_src = None
            if b_src is None or b_src.get_class().get_name() != "MaterialExpressionMultiply":
                continue
            try:
                tiling = MEL.get_input_node(b_src, "A")
                nz = MEL.get_input_node(b_src, "B")
            except Exception:  # noqa: BLE001
                continue
            if tiling is None or "ScalarParameter" not in tiling.get_class().get_name():
                try:
                    tiling, nz = nz, tiling
                except Exception:  # noqa: BLE001
                    pass
                if tiling is None or "ScalarParameter" not in tiling.get_class().get_name():
                    D["skipped"].append("divide without scalar tiling: " + node.get_name())
                    continue
            ok = MEL.connect_material_expressions(tiling, "", node, "B")
            D["rewired"].append({
                "divide": node.get_name(),
                "tiling": describe(tiling),
                "nz_term": describe(nz) if nz is not None else None,
                "ok": bool(ok),
            })
        MEL.recompile_material(mat)
        EAL.save_loaded_asset(mat)
        log("rewired %d UV divides" % len(D["rewired"]))

    mi_dst = INST + "/MI_W3_NoStretch"
    if not EAL.does_asset_exist(mi_dst) and mat is not None:
        mi = EAL.duplicate_asset(INST + "/MI_GroundTerrain_S50", mi_dst)
        if mi is not None:
            MEL.set_material_instance_parent(mi, mat)
            EAL.save_loaded_asset(mi)
            log("created " + mi_dst)
    with open(OUT, "w", encoding="utf-8") as fh:
        json.dump(D, fh, indent=1, ensure_ascii=False)
    log("wrote " + OUT)


main()
