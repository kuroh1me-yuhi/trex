# S28: import/repair the boulder_01 curated mesh.
# The Interchange re-import of boulder_01_2k.gltf produced textures + material but no
# StaticMesh on the S28 pass (other 7 glTF files imported fine). The S20.1 import of the
# same source is intact, so duplicate that mesh into the S28 folder, rebuild its S28 PBR
# material + LOD1, and append the ROCK_BOULDER row to s28_realassets.txt.
import json
import os

import unreal

PROJECT = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
SRC_MESH = "/Game/Realistic/Env/boulder_01/boulder_01_2k/StaticMeshes/boulder_01"
DEST_DIR = "/Game/Realistic/Env/S28/boulder_01"
MAT_DIR = "/Game/Realistic/Materials/S28"
MANIFEST = PROJECT + "/Content/Realistic/s28_realassets.txt"
REPORT = PROJECT + "/build/s28/boulder_report.json"

R = {"steps": [], "errors": []}


def log(msg):
    print("S28B " + msg)
    R["steps"].append(msg)


def fail(msg):
    R["errors"].append(msg)
    log("ERROR " + msg)


def mel():
    return unreal.MaterialEditingLibrary


def tools():
    return unreal.AssetToolsHelpers.get_asset_tools()


def add_expr(mat, cls, x, y):
    node = mel().create_material_expression(mat, cls, x, y)
    if node is None:
        raise RuntimeError("expr failed " + cls)
    return node


def mask_of(mat, src, r=False, g=False, b=False, a=False, x=0, y=0):
    node = add_expr(mat, unreal.MaterialExpressionComponentMask, x, y)
    node.set_editor_property("r", r)
    node.set_editor_property("g", g)
    node.set_editor_property("b", b)
    node.set_editor_property("a", a)
    name = str(mel().get_material_expression_input_names(node)[0])
    if not mel().connect_material_expressions(src, "", node, name):
        raise RuntimeError("mask connect failed")
    return node


def build_material(mi):
    path = MAT_DIR + "/M_S28_boulder_01"
    mat = unreal.load_asset(path)
    if mat is not None:
        for e in mel().get_material_expressions(mat):
            mel().delete_material_expression(mat, e)
    else:
        mat = tools().create_asset("M_S28_boulder_01", MAT_DIR, unreal.Material,
                                   unreal.MaterialFactoryNew())
    textures = {}
    for v in (mi.get_editor_property("texture_parameter_values") or []):
        info = v.get_editor_property("parameter_info")
        textures[str(info.get_editor_property("name"))] = v.get_editor_property("parameter_value")

    base = add_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, 0)
    base.set_editor_property("parameter_name", "BaseColorTexture")
    base.set_editor_property("texture", textures["BaseColorTexture"])
    mel().connect_material_property(base, "RGB", unreal.MaterialProperty.MP_BASE_COLOR)

    nrm = add_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, -260)
    nrm.set_editor_property("parameter_name", "NormalTexture")
    nrm.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    nrm.set_editor_property("texture", textures["NormalTexture"])
    mel().connect_material_property(nrm, "RGB", unreal.MaterialProperty.MP_NORMAL)

    rough = add_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, 520)
    rough.set_editor_property("parameter_name", "MetallicRoughnessTexture")
    rough.set_editor_property("texture", textures["MetallicRoughnessTexture"])
    rough_g = mask_of(mat, rough, g=True, x=-650, y=520)
    mel().connect_material_property(rough_g, "", unreal.MaterialProperty.MP_ROUGHNESS)
    metal = add_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, 760)
    metal.set_editor_property("parameter_name", "MetallicTexture")
    metal.set_editor_property("texture", textures["MetallicRoughnessTexture"])
    metal_b = mask_of(mat, metal, b=True, x=-650, y=760)
    mel().connect_material_property(metal_b, "", unreal.MaterialProperty.MP_METALLIC)

    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    mat.set_editor_property("two_sided", False)
    mat.set_editor_property("used_with_static_mesh", True)
    mat.set_editor_property("used_with_instanced_static_meshes", True)
    mel().layout_material_expressions(mat)
    mel().recompile_material(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    log("material " + mat.get_path_name())
    return mat


try:
    src = unreal.load_asset(SRC_MESH)
    if src is None:
        raise RuntimeError("S20 boulder source missing")
    unreal.EditorAssetLibrary.make_directory(DEST_DIR)
    dst = tools().duplicate_asset("boulder_01", DEST_DIR, src)
    if dst is None:
        raise RuntimeError("duplicate boulder failed")
    log("mesh " + dst.get_path_name())

    mats = list(dst.get_editor_property("static_materials"))
    mi = mats[0].get_editor_property("material_interface")
    mat = build_material(mi)
    dst.set_material(0, mat)

    s0 = unreal.StaticMeshReductionSettings()
    s0.set_editor_property("percent_triangles", 1.0)
    s0.set_editor_property("screen_size", 1.0)
    s1 = unreal.StaticMeshReductionSettings()
    s1.set_editor_property("percent_triangles", 0.40)
    s1.set_editor_property("screen_size", 0.35)
    opts = unreal.StaticMeshReductionOptions()
    opts.set_editor_property("auto_compute_lod_screen_size", False)
    opts.set_editor_property("reduction_settings", [s0, s1])
    sub = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
    ret = sub.set_lods_with_notification(dst, opts, True)
    unreal.EditorAssetLibrary.save_loaded_asset(dst)
    tris = [dst.get_num_triangles(i) for i in range(dst.get_num_lods())]
    log("lod ret=%d lods=%d tris=%s" % (ret, dst.get_num_lods(), tris))

    box = dst.get_bounding_box()
    native = max(box.max.x - box.min.x, box.max.y - box.min.y, box.max.z - box.min.z)
    base_scale = 320.0 / native
    z_offset = -box.min.z * base_scale
    line = "|".join([
        "ROCK_BOULDER", "boulder_01", dst.get_path_name(), "%.5f" % base_scale, "%.3f" % z_offset,
        "320.0", str(tris[0]), str(dst.get_num_lods()),
        "/Game/Realistic/Materials/S28/M_S28_boulder_01.M_S28_boulder_01",
        "https://polyhaven.com/a/boulder_01", "CC0", "12.91",
    ])
    with open(MANIFEST, "r", encoding="utf-8") as handle:
        lines = [l.rstrip("\n") for l in handle if l.strip() and not l.startswith("#")]
    lines = [l for l in lines if not l.startswith("ROCK_BOULDER|")]
    lines.append(line)
    header = ["# S28 curated realistic assets (generated by Tools/art/import_s28_realassets.py)",
              "# kind|key|asset|base_scale|z_offset_cm|target_cm|tris|lods|material|source_url|license|package_mb"]
    with open(MANIFEST, "w", encoding="utf-8") as handle:
        handle.write("\n".join(header + lines) + "\n")
    log("manifest updated: " + line)
    R["ok"] = len(R["errors"]) == 0
except Exception as exc:  # noqa: BLE001
    fail("fatal %r" % (exc,))
    R["ok"] = False

os.makedirs(os.path.dirname(REPORT), exist_ok=True)
with open(REPORT, "w", encoding="utf-8") as handle:
    json.dump(R, handle, indent=2, ensure_ascii=False)
print("S28_BOULDER_OK" if R.get("ok") else "S28_BOULDER_FAIL")
unreal.SystemLibrary.quit_editor()
