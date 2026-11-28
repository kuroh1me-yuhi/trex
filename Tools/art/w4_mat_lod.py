"""W4: flat tree material + LOD generation test on the Oak static mesh."""
import unreal
import json
import time

OUT = {}
AT = unreal.AssetToolsHelpers.get_asset_tools()
MEL = unreal.MaterialEditingLibrary
SME = unreal.StaticMeshEditorSubsystem()


def log(k, v):
    OUT[k] = str(v)
    unreal.log("[W4MAT] %s = %s" % (k, v))


# ---- material M_Tree_Flat ----
mat_path = "/Game/PCG/Trees/M_Tree_Flat"
mat = unreal.load_asset(mat_path)
if mat is None:
    factory = unreal.MaterialFactoryNew()
    mat = AT.create_asset("M_Tree_Flat", "/Game/PCG/Trees", unreal.Material, factory)
    if mat:
        try:
            mat.set_editor_property("two_sided", True)
        except Exception as e:  # noqa
            log("twosided_err", e)
        vn = MEL.create_material_expression(mat, unreal.MaterialExpressionVertexNormalWS, -700, 0)
        mask = MEL.create_material_expression(mat, unreal.MaterialExpressionComponentMask, -500, 0)
        mask.set_editor_property("r", False)
        mask.set_editor_property("g", False)
        mask.set_editor_property("b", True)
        mask.set_editor_property("a", False)
        ab = MEL.create_material_expression(mat, unreal.MaterialExpressionAbs, -320, 0)
        cl = MEL.create_material_expression(mat, unreal.MaterialExpressionClamp, -160, 0)
        bark = MEL.create_material_expression(mat, unreal.MaterialExpressionVectorParameter, -700, 220)
        bark.set_editor_property("parameter_name", "BarkColor")
        bark.set_editor_property("default_value", unreal.LinearColor(0.16, 0.11, 0.065, 1.0))
        leaf = MEL.create_material_expression(mat, unreal.MaterialExpressionVectorParameter, -700, 360)
        leaf.set_editor_property("parameter_name", "LeafColor")
        leaf.set_editor_property("default_value", unreal.LinearColor(0.075, 0.20, 0.065, 1.0))
        lerp = MEL.create_material_expression(mat, unreal.MaterialExpressionLinearInterpolate, 0, 160)
        rough = MEL.create_material_expression(mat, unreal.MaterialExpressionConstant, 0, 420)
        rough.set_editor_property("r", 0.92)
        MEL.connect_material_expressions(vn, "", mask, "")
        MEL.connect_material_expressions(mask, "", ab, "")
        MEL.connect_material_expressions(ab, "", cl, "")
        MEL.connect_material_expressions(bark, "", lerp, "A")
        MEL.connect_material_expressions(leaf, "", lerp, "B")
        MEL.connect_material_expressions(cl, "", lerp, "Alpha")
        MEL.connect_material_property(lerp, "", unreal.MaterialProperty.MP_BASE_COLOR)
        MEL.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
        try:
            MEL.recompile_material(mat)
        except Exception as e:  # noqa
            log("recompile_err", e)
        unreal.EditorAssetLibrary.save_loaded_asset(mat, False)
        log("material", "created")
else:
    log("material", "existing")

# ---- LOD test on Oak ----
sm = unreal.load_asset("/Game/PCG/Trees/SM_Tree_English_Oak_A")
log("sm", sm is not None)
if sm:
    # assign the flat material to slot 0
    if mat:
        try:
            mats = sm.get_editor_property("static_materials")
            mats[0].material_interface = mat
            sm.set_editor_property("static_materials", mats)
            log("assign_mat", "ok")
        except Exception as e:  # noqa
            log("assign_mat_err", e)
    try:
        ns = sm.get_editor_property("nanite_settings")
        ns.enabled = False
        sm.set_editor_property("nanite_settings", ns)
        log("nanite", "off")
    except Exception as e:  # noqa
        log("nanite_err", e)

    try:
        log("lod0", SME.get_lod_count(sm))
        log("verts0", SME.get_number_verts(sm, 0))
    except Exception as e:  # noqa
        log("stat_err", e)

    opts = unreal.StaticMeshReductionOptions()
    entries = []
    for pct, dev in ((0.25, 1.0), (0.06, 2.0), (0.015, 3.0)):
        rs = unreal.MeshReductionSettings()
        rs.set_editor_property("percent_triangles", pct)
        rs.set_editor_property("max_deviation", dev)
        try:
            rs.set_editor_property("base_lod_model", unreal.MeshLODSelectionType.ALL_MESH)
        except Exception:
            pass
        entries.append(rs)
    opts.set_editor_property("reduction_settings", entries)
    t0 = time.time()
    try:
        n = SME.set_lods(sm, opts)
        log("set_lods", n)
    except Exception as e:  # noqa
        log("set_lods_err", e)
    log("set_lods_sec", round(time.time() - t0, 1))
    try:
        log("lod_count", SME.get_lod_count(sm))
        for i in range(SME.get_lod_count(sm)):
            try:
                log("verts_%d" % i, SME.get_number_verts(sm, i))
            except Exception as e:  # noqa
                log("verts_err_%d" % i, e)
    except Exception as e:  # noqa
        log("lod_err", e)
    try:
        unreal.EditorAssetLibrary.save_loaded_asset(sm, False)
        log("saved", "1")
    except Exception as e:  # noqa
        log("save_err", e)

unreal.log("[W4MAT] " + json.dumps(OUT, indent=1))
with open("E:/gameset/build/w4/mat_lod.json", "w") as f:
    json.dump(OUT, f, indent=1)
try:
    unreal.SystemLibrary.quit_editor()
except Exception:
    pass
