"""world - S28 curated realistic asset import (UE 5.8 full editor python).

Imports a CURATED subset of G:\\ResourceLibrary into /Game/Realistic:
  * 3 tree meshes, 4 rock meshes, 3 grass clusters, 2 ferns, 3 ruin pieces
  * rebuilds their glTF materials as explicit S28 PBR materials
    (Masked foliage with the imported diffuse alpha, Opaque solids)
  * generates LOD1 (>= 2 levels) for every curated mesh
  * writes Content/Realistic/s28_realassets.txt (read by the C++ scene content layer)
  * writes build/s28/import_report.json

Run (full editor, not -run=pythonscript, because LODs need the StaticMeshEditorSubsystem):
  UnrealEditor-Cmd.exe E:/gameset/World.uproject -ExecutePythonScript=Tools/art/import_s28_realassets.py \
      -unattended -nullrhi -nosplash -stdout
"""
import json
import os
import traceback

import unreal

PROJECT_DIR = unreal.Paths.project_dir().replace("\\", "/").rstrip("/")
SRC = "G:/ResourceLibrary"
ENV_ROOT = "/Game/Realistic/Env"
S28_ENV = ENV_ROOT + "/S28"
MAT_ROOT = "/Game/Realistic/Materials/S28"
MANIFEST = PROJECT_DIR + "/Content/Realistic/s28_realassets.txt"
REPORT = PROJECT_DIR + "/build/s28/import_report.json"

# key -> (source gltf, material package/size for the report)
MODELS = {
    "island_tree_02": ("env/ph_island_tree_02/island_tree_02_2k.gltf", "https://polyhaven.com/a/island_tree_02", "CC0"),
    "quiver_tree_01": ("env/ph_quiver_tree_01/quiver_tree_01_2k.gltf", "https://polyhaven.com/a/quiver_tree_01", "CC0"),
    "dead_tree_trunk_02": ("env/ph_dead_tree_trunk_02/dead_tree_trunk_02_2k.gltf", "https://polyhaven.com/a/dead_tree_trunk_02", "CC0"),
    "boulder_01": ("env/ph_boulder_01/boulder_01_2k.gltf", "https://polyhaven.com/a/boulder_01", "CC0"),
    "rock_moss_set_01": ("env/ph_rock_moss_set_01/rock_moss_set_01_2k.gltf", "https://polyhaven.com/a/rock_moss_set_01", "CC0"),
    "grass_medium_01": ("env/ph_grass_medium_01/grass_medium_01_2k.gltf", "https://polyhaven.com/a/grass_medium_01", "CC0"),
    "fern_02": ("env/ph_fern_02/fern_02_2k.gltf", "https://polyhaven.com/a/fern_02", "CC0"),
    "modular_fort_01": ("env/ph_modular_fort_01/modular_fort_01_2k.gltf", "https://polyhaven.com/a/modular_fort_01", "CC0"),
}

# kind|key|mesh name|target dimension cm|dimension axis (z or max)|lod percent
CURATED = [
    ("TREE_BROADLEAF", "island_tree_02", "island_tree_02", 1100.0, "z", 0.45),
    ("TREE_QUIVER", "quiver_tree_01", "quiver_tree_01", 700.0, "z", 0.45),
    ("TREE_DEAD", "dead_tree_trunk_02", "dead_tree_trunk_02", 650.0, "z", 0.45),
    ("ROCK_BOULDER", "boulder_01", "boulder_01", 320.0, "max", 0.40),
    ("ROCK_MOSS1", "rock_moss_set_01", "rock_moss_set_01_rock01", 160.0, "max", 0.40),
    ("ROCK_MOSS2", "rock_moss_set_01", "rock_moss_set_01_rock02", 200.0, "max", 0.40),
    ("ROCK_MOSS3", "rock_moss_set_01", "rock_moss_set_01_rock03", 140.0, "max", 0.40),
    ("GRASS_A", "grass_medium_01", "grass_medium_01_large_a_LOD0", 100.0, "z", 0.60),
    ("GRASS_B", "grass_medium_01", "grass_medium_01_mid_a_LOD0", 80.0, "z", 0.60),
    ("GRASS_C", "grass_medium_01", "grass_medium_01_tall_a_LOD0", 110.0, "z", 0.60),
    ("FERN_A", "fern_02", "fern_02_a", 90.0, "z", 0.60),
    ("FERN_B", "fern_02", "fern_02_b", 120.0, "z", 0.60),
    ("RUIN_WALL_THIN", "modular_fort_01", "modular_fort_01_wall_thin_straight_02", 450.0, "z", 0.55),
    ("RUIN_WALL_THICK", "modular_fort_01", "modular_fort_01_wall_thick_straight_02", 450.0, "z", 0.55),
    ("RUIN_TOWER", "modular_fort_01", "modular_fort_01_tower_round", 800.0, "z", 0.55),
]

DATA = {"models": {}, "assets": [], "materials": [], "errors": []}


def log(msg):
    print("S28 " + msg)


def fail(msg):
    DATA["errors"].append(msg)
    log("ERROR " + msg)


def tools():
    return unreal.AssetToolsHelpers.get_asset_tools()


def mel():
    return unreal.MaterialEditingLibrary


def list_assets(path):
    return sorted(set(unreal.EditorAssetLibrary.list_assets(path, recursive=True, include_folder=False) or []))


def ensure_dir(path):
    if not unreal.EditorAssetLibrary.does_directory_exist(path):
        unreal.EditorAssetLibrary.make_directory(path)


def folder_mb(path):
    total = 0
    root = path.replace("/", "\\")
    for base, _dirs, files in os.walk(root):
        for name in files:
            try:
                total += os.path.getsize(os.path.join(base, name))
            except OSError:
                pass
    return round(total / (1024.0 * 1024.0), 2)


def import_task(filename, destination_path, destination_name):
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", filename)
    task.set_editor_property("destination_path", destination_path)
    task.set_editor_property("destination_name", destination_name)
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", True)
    tools().import_asset_tasks([task])
    return task


def find_mesh(key, mesh_name):
    for path in list_assets("%s/%s" % (S28_ENV, key)):
        asset = unreal.load_asset(path)
        if isinstance(asset, unreal.StaticMesh) and asset.get_name() == mesh_name:
            return asset
    return None


def mi_textures(mi):
    found = {}
    try:
        for value in (mi.get_editor_property("texture_parameter_values") or []):
            info = value.get_editor_property("parameter_info")
            name = str(info.get_editor_property("name"))
            found[name] = value.get_editor_property("parameter_value")
    except Exception as exc:  # noqa: BLE001
        fail("mi textures %s: %r" % (mi.get_name(), exc))
    return found


def mi_scalars(mi):
    found = {}
    try:
        for value in (mi.get_editor_property("scalar_parameter_values") or []):
            info = value.get_editor_property("parameter_info")
            name = str(info.get_editor_property("name"))
            found[name] = float(value.get_editor_property("parameter_value"))
    except Exception as exc:  # noqa: BLE001
        fail("mi scalars %s: %r" % (mi.get_name(), exc))
    return found


def add_expr(mat, cls, x, y):
    node = mel().create_material_expression(mat, cls, x, y)
    if node is None:
        raise RuntimeError("create_material_expression failed: %s" % cls)
    return node


def mask(mat, src, r=False, g=False, b=False, a=False, x=0, y=0):
    node = add_expr(mat, unreal.MaterialExpressionComponentMask, x, y)
    node.set_editor_property("r", r)
    node.set_editor_property("g", g)
    node.set_editor_property("b", b)
    node.set_editor_property("a", a)
    # ComponentMask's pin is NAME_None in UE 5.8 (the API reports "None"), not "Input".
    input_name = str(mel().get_material_expression_input_names(node)[0])
    if not mel().connect_material_expressions(src, "", node, input_name):
        raise RuntimeError("mask connect failed: %s -> %s.%s" % (src.get_name(), node.get_name(), input_name))
    return node


def mul_const(mat, src, value, x, y):
    node = add_expr(mat, unreal.MaterialExpressionMultiply, x, y)
    node.set_editor_property("const_b", float(value))
    mel().connect_material_expressions(src, "", node, "A")
    return node


def make_material(mi, foliage):
    name = "M_S28_" + mi.get_name()
    path = MAT_ROOT + "/" + name
    mat = unreal.load_asset(path)
    if mat is not None:
        for expr in mel().get_material_expressions(mat):
            mel().delete_material_expression(mat, expr)
    else:
        mat = tools().create_asset(name, MAT_ROOT, unreal.Material, unreal.MaterialFactoryNew())
    if mat is None:
        fail("could not create material " + path)
        return None

    textures = mi_textures(mi)
    base_tex = textures.get("BaseColorTexture")
    normal_tex = textures.get("NormalTexture")
    rough_tex = textures.get("MetallicRoughnessTexture")
    scalars = mi_scalars(mi)

    if base_tex is not None:
        base = add_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, 0)
        base.set_editor_property("parameter_name", "BaseColorTexture")
        base.set_editor_property("texture", base_tex)
        mel().connect_material_property(base, "RGB", unreal.MaterialProperty.MP_BASE_COLOR)
        if foliage:
            opacity = add_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, 220)
            opacity.set_editor_property("parameter_name", "OpacityTexture")
            opacity.set_editor_property("texture", base_tex)
            mel().connect_material_property(opacity, "A", unreal.MaterialProperty.MP_OPACITY_MASK)
    else:
        fail("no BaseColorTexture on " + mi.get_name())

    if normal_tex is not None:
        nrm = add_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, -260)
        nrm.set_editor_property("parameter_name", "NormalTexture")
        nrm.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
        nrm.set_editor_property("texture", normal_tex)
        mel().connect_material_property(nrm, "RGB", unreal.MaterialProperty.MP_NORMAL)

    if rough_tex is not None:
        rough = add_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, 520)
        rough.set_editor_property("parameter_name", "MetallicRoughnessTexture")
        rough.set_editor_property("texture", rough_tex)
        rough_g = mask(mat, rough, g=True, x=-650, y=520)
        rough_scale = scalars.get("RoughnessFactor", 1.0)
        if abs(rough_scale - 1.0) > 0.01:
            rough_g = mul_const(mat, rough_g, rough_scale, -480, 520)
        mel().connect_material_property(rough_g, "", unreal.MaterialProperty.MP_ROUGHNESS)

        metal = add_expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -900, 760)
        metal.set_editor_property("parameter_name", "MetallicTexture")
        metal.set_editor_property("texture", rough_tex)
        metal_b = mask(mat, metal, b=True, x=-650, y=760)
        metal_scale = scalars.get("MetallicFactor", 1.0)
        if abs(metal_scale - 1.0) > 0.01:
            metal_b = mul_const(mat, metal_b, metal_scale, -480, 760)
        mel().connect_material_property(metal_b, "", unreal.MaterialProperty.MP_METALLIC)
    else:
        zero = add_expr(mat, unreal.MaterialExpressionConstant, -650, 760)
        zero.set_editor_property("r", 0.0)
        mel().connect_material_property(zero, "", unreal.MaterialProperty.MP_METALLIC)

    try:
        mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED if foliage else unreal.BlendMode.BLEND_OPAQUE)
        mat.set_editor_property("two_sided", bool(foliage))
        mat.set_editor_property("opacity_mask_clip_value", 0.33)
        mat.set_editor_property("used_with_static_mesh", True)
        mat.set_editor_property("used_with_instanced_static_meshes", True)
    except Exception as exc:  # noqa: BLE001
        fail("material flags %s: %r" % (name, exc))

    mel().layout_material_expressions(mat)
    if not mel().recompile_material(mat):
        # Headless full-editor returns False even when the graph is valid (S21 precedent);
        # the saved asset is verified by the S28 material probe instead.
        log("recompile warning " + name)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    DATA["materials"].append({"name": name, "foliage": foliage, "path": mat.get_path_name()})
    log("material %s foliage=%d base=%s" % (name, 1 if foliage else 0,
                                            base_tex.get_path_name() if base_tex else "-"))
    return mat


def assign_material(mesh, index, material):
    try:
        mesh.set_material(index, material)
        return True
    except Exception as exc:  # noqa: BLE001
        fail("set_material %s[%d]: %r" % (mesh.get_name(), index, exc))
    try:
        mats = list(mesh.get_editor_property("static_materials"))
        mats[index].set_editor_property("material_interface", material)
        mesh.set_editor_property("static_materials", mats)
        return True
    except Exception as exc:  # noqa: BLE001
        fail("static_materials %s[%d]: %r" % (mesh.get_name(), index, exc))
    return False


def add_lod(mesh, percent):
    settings0 = unreal.StaticMeshReductionSettings()
    settings0.set_editor_property("percent_triangles", 1.0)
    settings0.set_editor_property("screen_size", 1.0)
    settings1 = unreal.StaticMeshReductionSettings()
    settings1.set_editor_property("percent_triangles", float(percent))
    settings1.set_editor_property("screen_size", 0.35)
    options = unreal.StaticMeshReductionOptions()
    options.set_editor_property("auto_compute_lod_screen_size", False)
    options.set_editor_property("reduction_settings", [settings0, settings1])
    subsystem = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
    before = mesh.get_num_lods()
    result = subsystem.set_lods_with_notification(mesh, options, True)
    after = mesh.get_num_lods()
    tris = [mesh.get_num_triangles(i) for i in range(after)]
    log("lod %s %d->%d (ret=%d) tris=%s" % (mesh.get_name(), before, after, result, tris))
    return after, tris


def main():
    log("project=%s" % PROJECT_DIR)
    ensure_dir(S28_ENV)
    ensure_dir(MAT_ROOT)
    # Only wipe S28-owned folders, never the S20.1 sample set.
    for root in (S28_ENV, MAT_ROOT, ENV_ROOT + "/S28Probe"):
        for asset_path in list_assets(root):
            try:
                unreal.EditorAssetLibrary.delete_asset(asset_path)
            except Exception as exc:  # noqa: BLE001
                log("wipe skip %s: %r" % (asset_path, exc))

    for key, (rel, _url, _license) in MODELS.items():
        source = SRC + "/" + rel
        if not os.path.exists(source.replace("/", "\\")):
            fail("missing source " + source)
            continue
        import_task(source, S28_ENV + "/" + key, key)
        DATA["models"][key] = {
            "source": source,
            "source_mb": folder_mb(os.path.dirname(source)),
            "license": _license,
            "url": _url,
        }
        log("imported %s" % key)

    manifest_lines = [
        "# S28 curated realistic assets (generated by Tools/art/import_s28_realassets.py)",
        "# kind|key|asset|base_scale|z_offset_cm|target_cm|tris|lods|material|source_url|license|package_mb",
    ]
    for kind, key, mesh_name, target_cm, axis, lod_percent in CURATED:
        mesh = find_mesh(key, mesh_name)
        if mesh is None:
            fail("mesh not found: %s/%s" % (key, mesh_name))
            continue
        box = mesh.get_bounding_box()
        size = [box.max.x - box.min.x, box.max.y - box.min.y, box.max.z - box.min.z]
        native = size[2] if axis == "z" else max(size)
        if native <= 1.0:
            fail("degenerate bounds %s %.3f" % (mesh_name, native))
            continue
        base_scale = target_cm / native
        z_offset = -box.min.z * base_scale

        mats = list(mesh.get_editor_property("static_materials"))
        material_paths = []
        for index, sm in enumerate(mats):
            mi = sm.get_editor_property("material_interface")
            if mi is None:
                continue
            mi_path = mi.get_path_name().lower()
            foliage = (("leaf" in mi_path or "leaves" in mi_path)) or ("grass" in mi_path) or ("fern" in mi_path)
            log("slot %s[%d] mi=%s foliage=%d" % (mesh.get_name(), index, mi.get_name(),
                                                  1 if foliage else 0))
            mat = make_material(mi, foliage)
            if mat is not None:
                assign_material(mesh, index, mat)
                material_paths.append(mat.get_path_name())

        lods, tris = add_lod(mesh, lod_percent)
        unreal.EditorAssetLibrary.save_loaded_asset(mesh)
        info = DATA["models"].get(key, {})
        manifest_lines.append("|".join(str(v) for v in [
            kind, key, mesh.get_path_name(), "%.5f" % base_scale, "%.3f" % z_offset,
            "%.1f" % target_cm, tris[0] if tris else 0, lods, ",".join(material_paths),
            info.get("url", ""), info.get("license", "CC0"), "%.2f" % info.get("source_mb", 0.0),
        ]))
        DATA["assets"].append({
            "kind": kind, "key": key, "mesh": mesh.get_path_name(), "base_scale": base_scale,
            "z_offset_cm": z_offset, "target_cm": target_cm, "native_cm": native,
            "tris": tris, "lods": lods, "materials": material_paths,
            "source_url": info.get("url", ""), "license": info.get("license", "CC0"),
            "source_mb": info.get("source_mb", 0.0),
        })
        log("curated %s %s scale=%.4f z=%.1f tris=%s" % (kind, mesh.get_name(), base_scale, z_offset, tris))

    os.makedirs(os.path.dirname(MANIFEST), exist_ok=True)
    with open(MANIFEST, "w", encoding="utf-8") as handle:
        handle.write("\n".join(manifest_lines) + "\n")
    log("manifest %s (%d lines)" % (MANIFEST, len(manifest_lines)))

    DATA["ok"] = len(DATA["errors"]) == 0 and len(DATA["assets"]) == len(CURATED)
    os.makedirs(os.path.dirname(REPORT), exist_ok=True)
    with open(REPORT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=2, ensure_ascii=False)
    log("S28IMPORT_OK" if DATA["ok"] else "S28IMPORT_FAIL errors=%d" % len(DATA["errors"]))
    unreal.SystemLibrary.quit_editor()


try:
    main()
except Exception:  # noqa: BLE001
    fail("fatal\n" + traceback.format_exc())
    DATA["ok"] = False
    os.makedirs(os.path.dirname(REPORT), exist_ok=True)
    with open(REPORT, "w", encoding="utf-8") as handle:
        json.dump(DATA, handle, indent=2, ensure_ascii=False)
    log("S28IMPORT_FAIL " + traceback.format_exc())
    unreal.SystemLibrary.quit_editor()



